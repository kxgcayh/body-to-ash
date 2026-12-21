// Body to Ash: a dead body that lies on a fire long enough burns to an ash pile.
#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"
#include "Cremation.h"

#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	struct Rule { std::string model; float radius{}, low{}, high{}, pile{}; bool forge{}; int seconds = -1; };
	using Clock = std::chrono::steady_clock;
	using cremation::Phase;
	using cremation::Shader;
	constexpr std::size_t kShaderCount = static_cast<std::size_t>(Shader::count);
	constexpr std::string_view kPlugin = "BodyToAsh.esp";
	constexpr std::array<RE::FormID, kShaderCount> kShaderIDs{ 0x800, 0x801, 0x802, 0x803, 0x804, 0x805, 0x806 };
	constexpr RE::FormID kSoundID = 0x810;
	constexpr RE::FormID kCollapseID = 0x812;
	constexpr std::uint32_t kPileRecord = 0x50494C45;

	struct Effects {
		Phase phase = Phase::off;
		RE::BSSoundHandle sound;
		bool shader = false;
	};
	struct Pile {
		RE::ActorHandle body;
		RE::ObjectRefHandle placed;
		RE::NiPoint3 pos;
		bool move;
		int tries = 0;
		float remaining = 0.f;
		Clock::time_point lastUpdate{};
		Effects effects;
		RE::BSSoundHandle collapse;
	};
	struct Fire { RE::FormID ref; const Rule* rule; RE::NiPoint3 pos; float scale; };
	struct Body {
		RE::ActorHandle handle;
		RE::FormID fire = 0;
		cremation::Heating heat;
		bool reported = false;
		bool protectedBody = false;
		Effects effects;
	};
	struct SavedPile { RE::FormID body; RE::NiPoint3 pos; std::uint32_t move; };

	std::vector<Rule>                   g_rules;
	int                                 g_seconds = 10;
	float                               g_scanRadius = 2500.f;
	float                               g_burnSeconds = 4.f;
	bool                                g_messages = false;
	bool                                g_dryRun = false;
	float                               g_pileScale = 0.5f;
	float                               g_forgeAhead = 167.f;
	cremation::Visuals                  g_visuals;
	bool                                g_logScans = false;
	bool                                g_audio = true;
	float                               g_volume = 0.75f;
	std::array<RE::TESEffectShader*, kShaderCount> g_shaders{};
	RE::BGSSoundDescriptorForm*         g_crackle = nullptr;
	RE::BGSSoundDescriptorForm*         g_collapse = nullptr;
	bool                                g_hasEffects = false;
	std::vector<Pile>                   g_piles;       // main thread only
	std::vector<SavedPile>              g_restoredPiles;
	std::atomic_bool                    g_placing = false;
	std::unordered_map<RE::FormID, cremation::PileSpots> g_perFire;
	RE::TESObjectACTI*                  g_pile = nullptr;
	RE::TESEffectShader*                g_flames = nullptr;
	std::unordered_map<RE::FormID, Body> g_bodies;      // on a fire now
	std::unordered_set<RE::FormID>       g_near;        // "near a fire" already logged
	std::atomic_bool                    g_queued = false;
	bool                                g_loading = false;
	bool                                g_clearLoadedEffects = false;
	unsigned                            g_playingSounds = 0;
	using cremation::kMaxSounds;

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
		float value{};
		const auto result = std::from_chars(s.data(), s.data() + s.size(), value);
		return result.ec == std::errc{} && std::isfinite(value) ? value : a_default;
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
				if (key == "seconds") g_seconds = static_cast<int>(std::clamp(Number(v[0], 10.f), 0.f, 86400.f));
				if (key == "scanradius") g_scanRadius = Number(v[0], 2500.f);
				if (key == "burnseconds") g_burnSeconds = std::clamp(Number(v[0], 4.f), 0.f, 86400.f);
				if (key == "pilescale") g_pileScale = std::clamp(Number(v[0], 0.5f), 0.1f, 2.f);
				if (key == "forgeahead") g_forgeAhead = Number(v[0], 167.f);
				if (key == "dryrun") g_dryRun = v[0] != "0";
				if (key == "logscans") g_logScans = Number(v[0], 0.f) != 0.f;
				if (key == "messages") g_messages = v[0] != "0";
			} else if (section == "[visuals]") {
				if (key == "progressiveburning") g_visuals.progressive = Number(v[0], 1.f) != 0.f;
				if (key == "smoke") g_visuals.smoke = Number(v[0], 1.f) != 0.f;
				if (key == "charring" && Number(v[0], 0.f) != 0.f) SKSE::log::warn("Charring is disabled in this build");
				if (key == "embers") g_visuals.embers = Number(v[0], 1.f) != 0.f;
				if (key == "ashglow") g_visuals.glow = Number(v[0], 1.f) != 0.f;
				if (key == "ashcoolingseconds") g_visuals.coolingSeconds = std::clamp(Number(v[0], 10.f), 0.f, 600.f);
				if (key == "visualquality") g_visuals.quality = static_cast<int>(std::clamp(Number(v[0], 2.f), 0.f, 2.f));
			} else if (section == "[audio]") {
				if (key == "enabled") g_audio = Number(v[0], 1.f) != 0.f;
				if (key == "volume") g_volume = std::clamp(Number(v[0], 0.75f), 0.f, 1.f);
			} else if (section == "[fires]" && v.size() >= 4) {
				Rule rule{ key, Number(v[0], 0.f), Number(v[1], 0.f), Number(v[2], 0.f), Number(v[3], 0.f) };
				for (std::size_t i = 4; i < v.size(); ++i) {
					const auto option = Lower(v[i]);
					if (option == "forge") rule.forge = true;
					else if (const int seconds = cremation::HeatOption(option); seconds >= 0) rule.seconds = seconds;
					else if (!option.empty()) SKSE::log::warn("ignored option \"{}\" for {}", v[i], key);
				}
				g_rules.push_back(std::move(rule));
			} else {
				SKSE::log::warn("ignored line: {}", line);
			}
		}
		SKSE::log::info("{} fire rules, {} seconds, scan radius {}", g_rules.size(), g_seconds, g_scanRadius);
		for (const auto& r : g_rules)
			if (r.seconds >= 0) SKSE::log::info("  {}: heat {} s", r.model, r.seconds);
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
		if (g_messages && !g_dryRun) RE::SendHUDMessage::ShowHUDMessage(("Body to Ash: " + a_text).c_str());
	}

	bool CanUpdate()
	{
		const auto* player = RE::PlayerCharacter::GetSingleton();
		auto* ui = RE::UI::GetSingleton();
		return !g_loading && player && player->Is3DLoaded() && ui && !ui->GameIsPaused();
	}

	void StopShaders(RE::ObjectRefHandle a_target)
	{
		if (auto* lists = RE::ProcessLists::GetSingleton()) {
			lists->ForEachShaderEffect([&](RE::ShaderReferenceEffect* effect) {
				if ((!a_target || effect->target == a_target) && effect->effectData &&
					std::ranges::find(g_shaders, effect->effectData) != g_shaders.end()) {
					effect->finished = true;
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}
	}

	RE::ObjectRefHandle ObjectHandle(RE::ActorHandle a_actor)
	{
		return RE::ObjectRefHandle(a_actor);
	}

	bool HasSound(const RE::BSSoundHandle& a_sound)
	{
		return a_sound.soundID != RE::BSSoundHandle::kInvalidID;
	}

	void StopSound(RE::BSSoundHandle& a_sound)
	{
		if (HasSound(a_sound)) {
			a_sound.Stop();
			a_sound = {};
			--g_playingSounds;
		}
	}

	void StartSound(RE::BSSoundHandle& a_sound, RE::TESObjectREFR& a_target,
		RE::BGSSoundDescriptorForm* a_descriptor, float a_gain)
	{
		auto* audio = RE::BSAudioManager::GetSingleton();
		const float volume = cremation::StartVolume(g_playingSounds, g_volume, a_gain);
		if (!audio || !g_hasEffects || !g_audio || g_dryRun || !a_descriptor || volume <= 0.f) return;
		RE::BSSoundHandle sound;
		if (!audio->GetSoundHandle(sound, a_descriptor) || !sound.IsValid()) return;
		sound.SetPosition(a_target.GetPosition());
		sound.SetObjectToFollow(a_target.Get3D());
		sound.SetVolume(volume);
		if (sound.Play()) {
			a_sound = sound;
			++g_playingSounds;
		} else {
			sound.Stop();
		}
	}

	void StopEffects(Effects& a_fx, RE::ObjectRefHandle a_target)
	{
		if (a_fx.shader && a_target) StopShaders(a_target);
		StopSound(a_fx.sound);
		a_fx = {};
	}


	void SetPhase(Effects& a_fx, RE::TESObjectREFR& a_target, Phase a_phase, float a_duration)
	{
		if (!g_hasEffects || g_dryRun || a_fx.phase == a_phase) return;
		// Keep one spatial loop across body phases, and remove only shaders owned by our ESP.
		const auto previous = a_fx.phase;
		if (a_fx.shader) StopShaders(a_target.GetHandle());
		a_fx.shader = false;
		a_fx.phase = a_phase;
		if (a_phase == Phase::smolder) StopSound(a_fx.sound);
		g_visuals.Play(previous, a_phase, a_duration, [&](Shader id, float duration) {
			auto* shader = g_shaders[static_cast<std::size_t>(id)];
			if (shader && duration > 0.f && a_target.ApplyEffectShader(shader, duration)) a_fx.shader = true;
		});
		const float gain = PhaseVolume(a_phase);
		if (HasSound(a_fx.sound)) a_fx.sound.SetVolume(g_volume * gain / kMaxSounds);
		else StartSound(a_fx.sound, a_target, g_crackle, gain);
		SKSE::log::info("phase {} [{:08X}]", static_cast<int>(a_phase), a_target.GetFormID());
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
		Pile p{ a_actor->GetHandle(), {}, a_fire.pos, a_fire.rule->pile > 0.f };
		if (!p.move) return p;
		const auto d = RE::PlayerCharacter::GetSingleton()->GetPosition() - a_fire.pos;
		// Large fire effects can have a much smaller footprint on the floor.
		const float dist = a_fire.rule->pile * std::clamp(a_fire.scale, 0.5f, 1.3f);
		const auto spot = g_perFire[a_fire.ref].Choose({ a_fire.pos.x, a_fire.pos.y, a_fire.pos.z },
			std::atan2(d.y, d.x), dist, [](auto point) { return GroundAt({ point.x, point.y, point.z }); });
		p.pos = { spot.x, spot.y, spot.z };
		return p;
	}

	// Runs every 0.1 s while a body burns, to place the pile before its model has loaded.
	void PlacePiles()
	{
		if (!CanUpdate()) {
			for (auto& p : g_piles) p.lastUpdate = {};
			return;
		}
		const auto now = Clock::now();
		std::erase_if(g_piles, [](Pile& p) {
			if (p.placed) return false;
			const auto body = p.body.get();
			if (!body || !body->Is3DLoaded()) StopEffects(p.effects, ObjectHandle(p.body));
			if (!body || ++p.tries > static_cast<int>((g_burnSeconds + 30.f) * 10.f)) {
				SKSE::log::warn("no ash pile to place");
				StopEffects(p.effects, ObjectHandle(p.body));
				return true;
			}
			const auto* extra = body->extraList.GetByType<RE::ExtraAshPileRef>();
			const auto  pile = extra ? extra->ashPileRef.get() : nullptr;
			if (!pile) return false;
			StopEffects(p.effects, ObjectHandle(p.body));
			const auto was = pile->GetPosition();
			pile->SetScale(g_pileScale);
			if (p.move) {
				pile->SetAngle({ 0.f, 0.f, pile->GetAngleZ() });
				pile->SetPosition(p.pos);
			}
			SKSE::log::info("ash pile [{:08X}] of {} [{:08X}] at ({:.0f}, {:.0f}, {:.0f}), was ({:.0f}, {:.0f}, {:.0f}), model loaded: {}", pile->GetFormID(),
				body->GetName(), body->GetFormID(), pile->GetPositionX(), pile->GetPositionY(), pile->GetPositionZ(), was.x, was.y, was.z, pile->Is3DLoaded());
			if (!g_hasEffects || g_dryRun) return true;
			p.placed = pile->GetHandle();
			p.tries = 0;
			return false;
		});
		std::erase_if(g_piles, [&](Pile& p) {
			if (!p.placed) return false;
			const auto pile = p.placed.get();
			if (pile && !pile->IsDisabled() && !pile->IsDeleted()) {
				if (!pile->Is3DLoaded() && p.effects.phase == Phase::off && ++p.tries <= 50) return false;
				if (pile->Is3DLoaded() && p.effects.phase == Phase::off) {
					const bool cool = g_visuals.Cool();
					p.remaining = cool ? g_visuals.coolingSeconds : 0.f;
					p.lastUpdate = now;
					StartSound(p.collapse, *pile, g_collapse, 0.85f);
					if (cool) SetPhase(p.effects, *pile, Phase::cool, p.remaining);
					else p.effects.phase = Phase::cool;
					return false;
				}
				if (pile->Is3DLoaded()) {
					if (p.lastUpdate != Clock::time_point{}) p.remaining -= std::chrono::duration<float>(now - p.lastUpdate).count();
					p.lastUpdate = now;
					if (HasSound(p.collapse) && !p.collapse.IsPlaying()) StopSound(p.collapse);
					if (p.remaining > 0.f) {
						if (p.effects.sound.IsValid()) {
							p.effects.sound.SetVolume(g_volume * PhaseVolume(Phase::cool) / kMaxSounds * p.remaining / g_visuals.coolingSeconds);
						}
						return false;
					}
					if (HasSound(p.collapse) && p.remaining > -1.f) return false;
					if (g_visuals.Cool()) SKSE::log::info("cooled [{:08X}]", pile->GetFormID());
				} else {
					SKSE::log::info("cooling skipped or interrupted [{:08X}]: model unavailable", pile->GetFormID());
				}
			}
			StopSound(p.collapse);
			StopEffects(p.effects, p.placed);
			return true;
		});
		g_placing = !g_piles.empty();
		if (g_logScans) {
			const auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - now).count();
			SKSE::log::info("pile update: {} tracked, {} sounds, {} us", g_piles.size(), g_playingSounds, us);
		}
	}

	void Scan()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* tes = RE::TES::GetSingleton();
		if (!tes || !CanUpdate()) return;

		const auto start = std::chrono::steady_clock::now();
		std::vector<Fire>                  fires, coals;
		std::vector<RE::NiPoint3>          forges;
		std::vector<RE::NiPointer<RE::Actor>> dead;
		int                                refs = 0;
		tes->ForEachReferenceInRange(player, g_scanRadius, [&](RE::TESObjectREFR* a_ref) {
			++refs;
			if (!a_ref || a_ref->IsDisabled() || a_ref->IsDeleted()) return RE::BSContainer::ForEachResult::kContinue;
			if (auto* actor = a_ref->As<RE::Actor>()) {
				if (!actor->IsPlayerRef() && actor->IsDead() && actor->Get3D() &&
					actor->GetActorRuntimeData().criticalStage == RE::ACTOR_CRITICAL_STAGE::kNone &&
					!actor->extraList.HasType<RE::ExtraAshPileRef>()) dead.emplace_back(actor);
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

		std::unordered_set<RE::FormID> onFire;
		std::unordered_set<RE::FormID> nearFire;
		for (const auto& actor : dead) {
			const auto  id = actor->GetFormID();
			const auto handle = actor->GetHandle();
			if (std::ranges::any_of(g_piles, [&](const Pile& p) { return p.body == handle; })) continue;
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
			if (!inside) {
				if (bestFlat < 300.f) {
					nearFire.insert(id);
					if (!g_near.contains(id)) SKSE::log::info("near, not on fire: {}", where);
				}
				continue;
			}
			if (!onFire.insert(id).second) continue;
			auto& b = g_bodies[id];
			if (b.handle != handle) {
				StopEffects(b.effects, ObjectHandle(b.handle));
				b = {};
				b.handle = handle;
			}
			const bool entered = b.fire == 0;
			if (entered && !b.reported) SKSE::log::info("on fire: {}", where);
			b.fire = best->ref;
			const auto kept = Kept(actor.get());
			if (!kept.empty() || !g_pile || !g_flames) {
				StopEffects(b.effects, ObjectHandle(handle));
				if (!b.reported && !kept.empty()) Tell(std::format("{} is kept ({}).", actor->GetName(), kept));
				b.heat = {};
				b.fire = 0;
				b.reported = true;
				b.protectedBody = true;
				continue;
			}
			if (b.protectedBody) {
				b.protectedBody = false;
				b.reported = false;
			}
			if (b.reported) continue;
			const int missed = b.heat.away;
			const int  delay = best->rule->seconds >= 0 ? best->rule->seconds : g_seconds;
			const auto phase = b.heat.Contact(delay);
			if (missed)
				SKSE::log::info("resumed [{:08X}] at {} s after {} missed scans", id, b.heat.seconds, missed);
			if (phase == Phase::engulf) {
				b.reported = true;
				if (g_dryRun) {
					Tell(std::format("{} would burn now.", actor->GetName()));
				} else if (Burn(actor.get())) {
					auto p = PlanPile(actor.get(), *best);
					SetPhase(b.effects, *actor, Phase::engulf, g_burnSeconds);
					p.effects = std::exchange(b.effects, {});
					g_piles.push_back(std::move(p));
					g_placing = true;
					Tell(std::format("{} burns.", actor->GetName()));
					SKSE::log::info("  [{:08X}] sent to the script", id);
					g_bodies.erase(id);  // The pending pile now owns this body and its effects.
				} else {
					StopEffects(b.effects, ObjectHandle(handle));
					SKSE::log::error("[{:08X}] could not call the BodyToAsh script", id);
				}
			} else {
				SetPhase(b.effects, *actor, phase, static_cast<float>(delay - b.heat.seconds + 2));
			}
		}
		// Only an eligible corpse still in the scan can retain heat. The pile owns committed effects.
		std::erase_if(g_bodies, [&](auto& p) {
			if (onFire.contains(p.first)) return false;
			auto& b = p.second;
			const auto body = b.handle.get();
			const bool inRange = body && std::ranges::any_of(dead, [&](const auto& actor) {
				return actor.get() == body.get();
			});
			const int seconds = b.heat.seconds;
			if (inRange && !b.reported && Kept(body.get()).empty() && b.heat.Miss() == Phase::smolder) {
				if (b.heat.away == 1) {
					SKSE::log::info("paused [{:08X}] at {} s", p.first, seconds);
					SetPhase(b.effects, *body, Phase::smolder, 0.f);
				}
				return false;
			}
			StopEffects(b.effects, ObjectHandle(b.handle));
			if (b.reported) return true;
			SKSE::log::info("left the fire or unloaded: [{:08X}] after {} s", p.first, seconds);
			return true;
		});
		g_near.swap(nearFire);

		static std::size_t lastFires = 0, lastDead = 0, lastActive = 0;
		if (g_logScans || fires.size() != lastFires || dead.size() != lastDead || g_bodies.size() + g_piles.size() != lastActive) {
			const auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
			lastFires = fires.size();
			lastDead = dead.size();
			lastActive = g_bodies.size() + g_piles.size();
			SKSE::log::info("scan: {} objects, {} fires, {} forge markers, {} bodies, {} tracked, {} us",
				refs, lastFires, forges.size(), lastDead, lastActive, us);
		}
	}

	void Save(SKSE::SerializationInterface* a_serial)
	{
		for (const auto& p : g_piles) {
			if (p.placed) continue;
			const auto body = p.body.get();
			if (!body) continue;
			const SavedPile entry{ body->GetFormID(), p.pos, p.move ? 1u : 0u };
			if (!a_serial->WriteRecord(kPileRecord, 1, entry)) SKSE::log::warn("could not save ash placement");
		}
	}

	void Load(SKSE::SerializationInterface* a_serial)
	{
		g_restoredPiles.clear();
		std::uint32_t type, version, length;
		while (a_serial->GetNextRecordInfo(type, version, length)) {
			SavedPile p{};
			if (type != kPileRecord || version != 1 || length != sizeof(p)) continue;
			if (a_serial->ReadRecordData(p) != sizeof(p)) continue;
			if (!std::isfinite(p.pos.x) || !std::isfinite(p.pos.y) || !std::isfinite(p.pos.z) || p.move > 1) continue;
			RE::FormID body;
			if (a_serial->ResolveFormID(p.body, body)) {
				p.body = body;
				g_restoredPiles.push_back(p);
			}
		}
	}

	void Reset()
	{
		for (auto& [id, b] : g_bodies) StopEffects(b.effects, ObjectHandle(b.handle));
		for (auto& p : g_piles) {
			StopSound(p.collapse);
			StopEffects(p.effects, p.placed ? p.placed : ObjectHandle(p.body));
		}
		g_bodies.clear();
		g_near.clear();
		g_piles.clear();
		g_restoredPiles.clear();
		g_perFire.clear();
		g_placing = false;
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg->type == SKSE::MessagingInterface::kPreLoadGame || a_msg->type == SKSE::MessagingInterface::kNewGame) {
			Reset();
			g_loading = a_msg->type == SKSE::MessagingInterface::kPreLoadGame;
			g_clearLoadedEffects = true;
		}
		if (a_msg->type == SKSE::MessagingInterface::kPostLoadGame) {
			g_loading = false;
			if (a_msg->data && !g_dryRun) {
				for (const auto& p : g_restoredPiles) {
					if (auto* body = RE::TESForm::LookupByID<RE::Actor>(p.body); body && body->IsDead()) {
						const auto handle = body->GetHandle();
						if (std::ranges::none_of(g_piles, [&](const Pile& existing) { return existing.body == handle; })) {
							g_piles.push_back({ handle, {}, p.pos, p.move != 0 });
						}
					}
				}
				if (!g_piles.empty()) SKSE::log::info("restored {} pending ash placement(s)", g_piles.size());
				g_placing = !g_piles.empty();
			}
			g_restoredPiles.clear();
		}
		if (a_msg->type != SKSE::MessagingInterface::kDataLoaded) return;
		ReadIni();
		g_pile = RE::TESForm::LookupByID<RE::TESObjectACTI>(0x00001B);      // DefaultAshPile1
		g_flames = RE::TESForm::LookupByID<RE::TESEffectShader>(0x01B212);  // FireFXShader
		if (!g_pile || !g_flames) SKSE::log::error("vanilla ash pile or fire shader not found: nothing will burn");
		auto* data = RE::TESDataHandler::GetSingleton();
		if (data) {
			for (std::size_t i = 0; i < kShaderCount; ++i) {
				g_shaders[i] = data->LookupForm<RE::TESEffectShader>(kShaderIDs[i], kPlugin);
			}
			g_crackle = data->LookupForm<RE::BGSSoundDescriptorForm>(kSoundID, kPlugin);
			g_collapse = data->LookupForm<RE::BGSSoundDescriptorForm>(kCollapseID, kPlugin);
		}
		g_hasEffects = std::ranges::all_of(g_shaders, [](const auto* shader) { return shader != nullptr; });
		if (!g_hasEffects) SKSE::log::warn("{} missing, disabled or incomplete; using 0.2.4 burn effects", kPlugin);
		if (g_hasEffects && g_audio) {
			if (!g_crackle) SKSE::log::warn("{} combustion sound unavailable", kPlugin);
			if (!g_collapse) SKSE::log::warn("{} collapse sound unavailable", kPlugin);
		}
		SKSE::log::info("timings: heat {} burn {} cool {} quality {} dry {} audio {} limit {}",
			g_seconds, g_burnSeconds, g_visuals.coolingSeconds, g_visuals.quality, g_dryRun, g_audio, kMaxSounds);
		// No hooks: SKSE runs one scan a second on the main thread, and places piles in between. Never more than one task waiting.
		std::thread([] {
			unsigned ticks = 0;
			for (;;) {
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
				// A busy queue delays the scan. Start the next full interval only once it is queued.
				if (ticks < 10) ++ticks;
				const bool scan = ticks == 10;
				if ((scan || g_placing) && !g_queued.exchange(true)) {
					if (scan) ticks = 0;
					SKSE::GetTaskInterface()->AddTask([scan] {
						if (g_clearLoadedEffects && CanUpdate()) {
							if (!g_dryRun) StopShaders({});
							g_clearLoadedEffects = false;
						}
						if (g_placing) PlacePiles();
						if (scan) Scan();
						g_queued = false;
					});
				}
			}
		}).detach();
	}
}

extern "C" __declspec(dllexport) bool SKSEPlugin_Load(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, { .logName = "BodyToAsh" });
	SKSE::log::info("Body to Ash 0.4.0");
	auto* serialization = SKSE::GetSerializationInterface();
	serialization->SetUniqueID(0x42544153);
	serialization->SetSaveCallback(Save);
	serialization->SetLoadCallback(Load);
	return SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
}

extern "C" __declspec(dllexport) constinit SKSE::PluginVersionData SKSEPlugin_Version = []() noexcept {
	SKSE::PluginVersionData v;
	v.PluginVersion({ 0, 4, 0, 0 });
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
