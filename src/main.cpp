// Body to Ash: a dead body that lies on a fire long enough burns to an ash pile.
#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"

#include <atomic>
#include <charconv>
#include <chrono>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	struct Rule { std::string model; float radius{}, low{}, high{}, pile{}; bool forge{}; };
	struct Pile { RE::ActorHandle body; RE::NiPoint3 pos; bool move; int tries; };  // ash pile still to be placed
	struct Fire { RE::FormID ref; const Rule* rule; RE::NiPoint3 pos; float scale; };
	struct Body { int seconds{}, away{}; bool reported{}; };

	std::vector<Rule>                   g_rules;
	int                                 g_seconds = 10;
	float                               g_scanRadius = 2500.f;
	float                               g_burnSeconds = 4.f;
	bool                                g_messages = false;
	bool                                g_dryRun = false;
	float                               g_pileScale = 0.5f;
	float                               g_forgeAhead = 167.f;
	std::vector<Pile>                   g_piles;       // main thread only
	std::atomic_bool                    g_placing = false;
	std::unordered_map<RE::FormID, int> g_perFire;     // piles already put around each fire
	RE::TESObjectACTI*                  g_pile = nullptr;
	RE::TESEffectShader*                g_flames = nullptr;
	std::unordered_set<RE::FormID>       g_burned;      // sent to the script since the last load
	std::unordered_map<RE::FormID, Body> g_bodies;      // on a fire now
	std::unordered_set<RE::FormID>       g_near;        // "near a fire" already logged
	std::atomic_bool                    g_queued = false;

	constexpr const char* kIni = "Data/SKSE/Plugins/BodyToAsh.ini";

	std::string Trim(std::string s)
	{
		const auto a = s.find_first_not_of(" \t\r\xEF\xBB\xBF"), b = s.find_last_not_of(" \t\r");
		return a == std::string::npos ? "" : s.substr(a, b - a + 1);
	}

	std::string Lower(std::string s)
	{
		for (auto& c : s) c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return s;
	}

	float Number(const std::string& s, float a_default)
	{
		float v = a_default;
		std::from_chars(s.data(), s.data() + s.size(), v);
		return v;
	}

	void ReadIni()
	{
		std::ifstream f(kIni);
		if (!f) { SKSE::log::error("cannot read {}", kIni); return; }
		std::string line, section;
		while (std::getline(f, line)) {
			line = Trim(line);
			if (line.empty() || line[0] == ';') continue;
			if (line[0] == '[') { section = Lower(line); continue; }
			const auto eq = line.find('=');
			if (eq == std::string::npos) continue;
			const auto key = Lower(Trim(line.substr(0, eq)));
			std::vector<std::string> v;
			for (std::size_t p = eq + 1; p <= line.size();) {
				const auto c = std::min(line.find(',', p), line.size());
				v.push_back(Trim(line.substr(p, c - p)));
				p = c + 1;
			}
			if (section == "[general]") {
				if (key == "seconds") g_seconds = static_cast<int>(Number(v[0], 10.f));
				if (key == "scanradius") g_scanRadius = Number(v[0], 2500.f);
				if (key == "burnseconds") g_burnSeconds = Number(v[0], 4.f);
				if (key == "pilescale") g_pileScale = std::clamp(Number(v[0], 0.5f), 0.1f, 2.f);
				if (key == "forgeahead") g_forgeAhead = Number(v[0], 167.f);
				if (key == "dryrun") g_dryRun = v[0] != "0";
				if (key == "messages") g_messages = v[0] != "0";
			} else if (section == "[fires]" && v.size() >= 4) {
				g_rules.push_back({ key, Number(v[0], 0.f), Number(v[1], 0.f), Number(v[2], 0.f), Number(v[3], 0.f), v.size() > 4 && Lower(v[4]) == "forge" });
			} else {
				SKSE::log::warn("ignored line: {}", line);
			}
		}
		SKSE::log::info("{} fire rules, {} seconds, scan radius {}", g_rules.size(), g_seconds, g_scanRadius);
	}

	const Rule* FindRule(const RE::TESBoundObject* a_base)
	{
		static std::unordered_map<RE::FormID, const Rule*> cache;
		const auto id = a_base->GetFormID();
		const bool dynamic = id >= 0xFF000000;  // runtime forms reuse their IDs
		if (!dynamic)
			if (const auto it = cache.find(id); it != cache.end()) return it->second;
		const Rule* found = nullptr;
		if (const auto* m = a_base->As<RE::TESModel>(); m && m->GetModel()) {
			const auto path = Lower(m->GetModel());
			for (const auto& r : g_rules)
				if (path.find(r.model) != std::string::npos) { found = &r; break; }
		}
		if (!dynamic) cache[id] = found;
		return found;
	}

	bool IsForgeMarker(const RE::TESBoundObject* a_base)
	{
		const auto* f = a_base->As<RE::TESFurniture>();
		return f && f->workBenchData.benchType == RE::TESFurniture::WorkBenchData::BenchType::kCreateObject &&
		       f->GetModel() && Lower(f->GetModel()).find("forge") != std::string::npos;
	}

	std::string Kept(RE::Actor* a_actor)
	{
		const auto* base = a_actor->GetActorBase();
		if (a_actor->IsEssential()) return "essential";
		if (base && base->IsUnique()) return "unique";
		// ActorTypeDragon: the game burns dragons itself when their soul is absorbed.
		if (base && (base->HasKeywordID(0x035D59) || (base->race && base->race->HasKeywordID(0x035D59)))) return "dragon";
		if (base && (base->HasKeywordID(0x000EDF) || (base->race && base->race->HasKeywordID(0x000EDF)))) return "cannot disintegrate";
		if (const auto* x = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
			RE::BSReadLockGuard lock(x->lock);
			for (const auto* a : x->aliases)
				if (a && a->alias && (a->alias->IsQuestObject() || a->alias->IsEssential()))
					return std::format("needed by quest {}", a->quest ? a->quest->GetFormEditorID() : "?");
		}
		return "";
	}

	void Tell(const std::string& a_text)
	{
		SKSE::log::info("{}", a_text);
		if (g_messages) RE::SendHUDMessage::ShowHUDMessage(("Body to Ash: " + a_text).c_str());
	}

	// The script repeats the vanilla ash pile steps; the engine moves nothing, the loot stays in the body behind the pile.
	bool Burn(RE::Actor* a_actor)
	{
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm || !g_pile || !g_flames) return false;
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> result;
		auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(a_actor), static_cast<RE::TESObjectACTI*>(g_pile),
			static_cast<RE::TESEffectShader*>(g_flames), static_cast<float>(g_burnSeconds));
		return vm->DispatchStaticCall("BodyToAsh", "Burn", args, result);
	}

	// Height of the ground or floor at a point near the fire; the fire's own height when the ray finds nothing believable.
	float GroundAt(const RE::NiPoint3& a_pos)
	{
		const auto* cell = RE::PlayerCharacter::GetSingleton()->GetParentCell();
		auto*       world = cell ? cell->GetbhkWorld() : nullptr;
		if (!world) return a_pos.z;
		const float scale = RE::bhkWorld::GetWorldScale();
		const RE::NiPoint3 from{ a_pos.x, a_pos.y, a_pos.z + 100.f }, to{ a_pos.x, a_pos.y, a_pos.z - 150.f };
		RE::bhkPickData pick;
		pick.rayInput.from = from * scale;
		pick.rayInput.to = to * scale;
		pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
		{
			RE::BSReadLockGuard lock(world->worldLock);
			world->PickObject(pick);
		}
		if (!pick.rayOutput.HasHit()) return a_pos.z;
		const float z = from.z + (to.z - from.z) * pick.rayOutput.hitFraction;
		return std::abs(z - a_pos.z) <= 80.f ? z : a_pos.z;
	}

	// Beside the fire, on the player's side. Later piles go left and right of the first so that they do not overlap.
	Pile PlanPile(RE::Actor* a_actor, const Fire& a_fire)
	{
		Pile p{ a_actor->GetHandle(), a_fire.pos, a_fire.rule->pile > 0.f, 0 };
		if (!p.move) return p;
		static constexpr float side[] = { 35.f, -35.f, 85.f, -85.f, 135.f, -135.f, 180.f };
		const auto  d = RE::PlayerCharacter::GetSingleton()->GetPosition() - a_fire.pos;
		// Fire effects are often scaled up without being wider on the floor (1.92 in the Riverwood inn), so limit the scale here.
		const float dist = a_fire.rule->pile * std::clamp(a_fire.scale, 0.5f, 1.3f);
		const int   first = g_perFire[a_fire.ref]++;
		for (int i = 0; i < static_cast<int>(std::size(side)); ++i) {
			const float angle = std::atan2(d.y, d.x) + side[(first + i) % std::size(side)] * 0.0174533f;
			p.pos = { a_fire.pos.x + std::cos(angle) * dist, a_fire.pos.y + std::sin(angle) * dist, a_fire.pos.z };
			const float z = GroundAt(p.pos);
			p.pos.z = z + 4.f;
			if (std::abs(z - a_fire.pos.z) <= 40.f) break;  // otherwise a table or a wall: try the next place
		}
		return p;
	}

	// Runs every 0.1 s while a body burns, to place the pile before its model has loaded.
	void PlacePiles()
	{
		std::erase_if(g_piles, [](Pile& p) {
			const auto body = p.body.get();
			if (!body || ++p.tries > 300) { SKSE::log::warn("no ash pile to place"); return true; }
			const auto* extra = body->extraList.GetByType<RE::ExtraAshPileRef>();
			const auto  pile = extra ? extra->ashPileRef.get() : nullptr;
			if (!pile) return false;
			const auto was = pile->GetPosition();
			pile->SetScale(g_pileScale);
			if (p.move) {
				pile->SetAngle({ 0.f, 0.f, pile->GetAngleZ() });
				pile->SetPosition(p.pos);
			}
			SKSE::log::info("ash pile [{:08X}] of {} at ({:.0f}, {:.0f}, {:.0f}), was ({:.0f}, {:.0f}, {:.0f}), model loaded: {}", pile->GetFormID(),
				body->GetName(), pile->GetPositionX(), pile->GetPositionY(), pile->GetPositionZ(), was.x, was.y, was.z, pile->Is3DLoaded());
			return true;
		});
		g_placing = !g_piles.empty();
	}

	void Scan()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* tes = RE::TES::GetSingleton();
		auto* ui = RE::UI::GetSingleton();
		if (!player || !player->Is3DLoaded() || !tes || !ui || ui->GameIsPaused()) return;

		const auto start = std::chrono::steady_clock::now();
		std::vector<Fire>                  fires, coals;
		std::vector<RE::NiPoint3>          forges;
		std::vector<RE::NiPointer<RE::Actor>> dead;
		int                                refs = 0;
		tes->ForEachReferenceInRange(player, g_scanRadius, [&](RE::TESObjectREFR* a_ref) {
			++refs;
			if (!a_ref || a_ref->IsDisabled() || a_ref->IsDeleted()) return RE::BSContainer::ForEachResult::kContinue;
			if (auto* actor = a_ref->As<RE::Actor>()) {
				if (!actor->IsPlayerRef() && actor->IsDead() && actor->Get3D() && !g_burned.contains(actor->GetFormID()) &&
					actor->GetActorRuntimeData().criticalStage == RE::ACTOR_CRITICAL_STAGE::kNone) dead.emplace_back(actor);
			} else if (const auto* base = a_ref->GetBaseObject()) {
				const bool  marker = IsForgeMarker(base);
				const auto* rule = FindRule(base);
				if (marker) {
					// Most forges are part of a house model. The coals lie straight ahead of the place where the smith stands.
					forges.push_back(a_ref->GetPosition());
					auto        pos = a_ref->GetPosition();
					const float z = a_ref->GetAngleZ();
					pos.x += std::sin(z) * g_forgeAhead;
					pos.y += std::cos(z) * g_forgeAhead;
					if (rule) coals.push_back({ a_ref->GetFormID(), rule, pos, 1.f });
				} else if (rule) {
					fires.push_back({ a_ref->GetFormID(), rule, a_ref->GetPosition(), a_ref->GetScale() });
				}
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		std::erase_if(fires, [&](const Fire& f) {
			return f.rule->forge && std::ranges::none_of(forges, [&](const auto& p) { return p.GetDistance(f.pos) < 400.f; });
		});

		// A forge that has its own model rule keeps that one.
		const auto known = fires.size();
		for (const auto& c : coals)
			if (std::none_of(fires.begin(), fires.begin() + known, [&](const Fire& f) { return std::hypot(f.pos.x - c.pos.x, f.pos.y - c.pos.y) < 150.f; }))
				fires.push_back(c);

		static std::size_t lastFires = 0, lastDead = 0;
		if (fires.size() != lastFires || dead.size() != lastDead) {
			lastFires = fires.size(); lastDead = dead.size();
			const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
			SKSE::log::info("scan: {} objects, {} fires, {} forge markers, {} bodies, {} us", refs, fires.size(), forges.size(), dead.size(), us);
		}

		std::unordered_set<RE::FormID> onFire;
		for (const auto& actor : dead) {
			const auto  id = actor->GetFormID();
			// Not the 3D bound's centre: it was missed on a moved body (2026-12-15). Either point on the fire counts.
			const auto  ref = actor->GetPosition();
			const auto* spine = actor->GetNodeByName("NPC Spine1 [Spn1]");
			const RE::NiPoint3 points[] = { ref, spine ? spine->world.translate : ref };
			RE::NiPoint3 c = ref;
			const Fire* best = nullptr;
			float       bestFlat = 0.f;
			bool        inside = false;
			for (const auto& f : fires) for (const auto& point : points) {
				const auto  d = point - f.pos;
				const float flat = std::hypot(d.x, d.y);
				const bool  in = flat <= f.rule->radius * f.scale && d.z >= f.rule->low * f.scale && d.z <= f.rule->high * f.scale;
				if (!best || (in && !inside) || (in == inside && flat < bestFlat)) { best = &f; bestFlat = flat; inside = in; c = point; }
			}
			if (!best) continue;
			const auto where = std::format("{} [{:08X}] and {} [{:08X}], {:.0f} units away, height {:+.0f}",
				actor->GetName(), id, best->rule->model, best->ref, bestFlat, c.z - best->pos.z);
			if (bestFlat < 300.f) {
				// Log every point when the body has moved, so a miss can be explained.
				static std::unordered_map<RE::FormID, RE::NiPoint3> last;
				if (auto [it, isNew] = last.try_emplace(id, points[1]); isNew || it->second.GetDistance(points[1]) > 15.f) {
					it->second = points[1];
					const auto off = [&](const RE::NiPoint3& q) { const auto d = q - best->pos; return std::format("{:.0f}/{:+.0f}", std::hypot(d.x, d.y), d.z); };
					SKSE::log::info("  moved: {} [{:08X}] distance/height: position {}, spine {}, 3D centre {}", actor->GetName(), id,
						off(points[0]), spine ? off(points[1]) : "none", off(actor->Get3D()->worldBound.center));
				}
			}
			if (!inside) {
				if (bestFlat < 300.f && g_near.insert(id).second) SKSE::log::info("near, not on fire: {}", where);
				continue;
			}
			onFire.insert(id);
			auto& b = g_bodies[id];
			b.away = 0;
			if (b.seconds++ == 0) SKSE::log::info("on fire: {}", where);
			if (b.seconds >= g_seconds && !b.reported) {
				b.reported = true;
				const auto kept = Kept(actor.get());
				if (!kept.empty()) {
					Tell(std::format("{} is kept ({}).", actor->GetName(), kept));
				} else if (g_dryRun) {
					Tell(std::format("{} would burn now.", actor->GetName()));
				} else if (Burn(actor.get())) {
					g_burned.insert(id);
					g_piles.push_back(PlanPile(actor.get(), *best));
					g_placing = true;
					Tell(std::format("{} burns.", actor->GetName()));
					SKSE::log::info("  [{:08X}] sent to the script", id);
				} else {
					SKSE::log::error("[{:08X}] could not call the BodyToAsh script", id);
				}
			}
		}
		// A body that rolls off may roll back: forget it only after 3 seconds away.
		std::erase_if(g_bodies, [&](auto& p) {
			if (onFire.contains(p.first) || ++p.second.away < 3) return false;
			SKSE::log::info("left the fire or unloaded: [{:08X}] after {} s", p.first, p.second.seconds);
			g_near.erase(p.first);
			return true;
		});
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg->type == SKSE::MessagingInterface::kPreLoadGame || a_msg->type == SKSE::MessagingInterface::kNewGame) {
			g_bodies.clear();
			g_near.clear();
			g_burned.clear();
			g_piles.clear();
			g_perFire.clear();
			g_placing = false;
		}
		if (a_msg->type != SKSE::MessagingInterface::kDataLoaded) return;
		ReadIni();
		g_pile = RE::TESForm::LookupByID<RE::TESObjectACTI>(0x00001B);      // DefaultAshPile1
		g_flames = RE::TESForm::LookupByID<RE::TESEffectShader>(0x01B212);  // FireFXShader
		if (!g_pile || !g_flames) SKSE::log::error("vanilla ash pile or fire shader not found: nothing will burn");
		// No hooks: SKSE runs one scan a second on the main thread, and places piles in between. Never more than one task waiting.
		std::thread([] {
			for (unsigned tick = 1;; ++tick) {
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
				const bool scan = tick % 10 == 0;
				if ((scan || g_placing) && !g_queued.exchange(true))
					SKSE::GetTaskInterface()->AddTask([scan] {
						if (g_placing) PlacePiles();
						if (scan) Scan();
						g_queued = false;
					});
			}
		}).detach();
	}
}

extern "C" __declspec(dllexport) bool SKSEPlugin_Load(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, { .logName = "BodyToAsh" });
	SKSE::log::info("Body to Ash 0.2.4");
	return SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
}

extern "C" __declspec(dllexport) constinit SKSE::PluginVersionData SKSEPlugin_Version = []() noexcept {
	SKSE::PluginVersionData v;
	v.PluginVersion({ 0, 2, 4, 0 });
	v.PluginName("BodyToAsh");
	v.AuthorName("kxgcayh");
	v.UsesAddressLibrary();
	v.UsesUpdatedStructs();
	v.versionIndependenceEx = SKSE::PluginVersionData::kVersionIndependentEx_AddressLibraryV5 | SKSE::PluginVersionData::kVersionIndependentEx_NoStructUse;
	v.CompatibleVersions({ SKSE::RUNTIME_SSE_1_7_104 });
	return v;
}();

extern "C" __declspec(dllexport) bool SKSEPlugin_Query(const SKSE::QueryInterface*, SKSE::PluginInfo* a_info)
{
	a_info->infoVersion = SKSE::PluginInfo::kVersion;
	a_info->name = "BodyToAsh";
	a_info->version = 1;
	return true;
}
