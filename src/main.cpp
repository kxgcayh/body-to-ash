// Body to Ash: a dead body that lies on a fire long enough burns to an ash pile.
#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"
#include "Cremation.h"

#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <mutex>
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
		bool reduced = false;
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
	struct Lit { RE::ActorHandle handle; cremation::Source source; int seconds; };
	struct Ignition {
		bool torch = true;
		bool spells = true;
		bool weapons = false;
		bool inCombat = false;
		int  hold = 3;
		int  hits = 3;
		int  torchSeconds = 16;
		int  spellSeconds = 11;
		int  weaponSeconds = 11;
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
	Ignition                            g_ignition;
	int                                 g_fullEffects = 5;
	std::unordered_map<RE::FormID, Lit> g_lit;         // burning without a fire under them
	cremation::Hold                     g_hold;
	cremation::Hits                     g_hits;
	std::mutex                          g_hitLock;
	std::vector<std::pair<RE::FormID, RE::FormID>> g_newHits;  // body, weapon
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
				if (key == "fulleffectbodies") g_fullEffects = static_cast<int>(std::clamp(Number(v[0], 5.f), 0.f, 100.f));
				if (key == "visualquality") g_visuals.quality = static_cast<int>(std::clamp(Number(v[0], 2.f), 0.f, 2.f));
			} else if (section == "[ignition]") {
				const auto seconds = [&](float a_default) { return static_cast<int>(std::clamp(Number(v[0], a_default), 0.f, 86400.f)); };
				if (key == "torch") g_ignition.torch = Number(v[0], 1.f) != 0.f;
				if (key == "firespells") g_ignition.spells = Number(v[0], 1.f) != 0.f;
				if (key == "fireweapons") g_ignition.weapons = Number(v[0], 0.f) != 0.f;
				if (key == "incombat") g_ignition.inCombat = Number(v[0], 0.f) != 0.f;
				if (key == "holdseconds") g_ignition.hold = std::max(1, seconds(3.f));
				if (key == "weaponhits") g_ignition.hits = std::max(1, seconds(3.f));
				if (key == "torchseconds") g_ignition.torchSeconds = seconds(16.f);
				if (key == "spellseconds") g_ignition.spellSeconds = seconds(11.f);
				if (key == "weaponseconds") g_ignition.weaponSeconds = seconds(11.f);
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


	// Bodies that burn or cool with every effect right now.
	int FullEffects()
	{
		const auto full = [](const Effects& a_fx) { return a_fx.phase != Phase::off && !a_fx.reduced; };
		return static_cast<int>(std::ranges::count_if(g_bodies, [&](const auto& b) { return full(b.second.effects); }) +
			std::ranges::count_if(g_piles, [&](const Pile& p) { return full(p.effects); }));
	}

	void SetPhase(Effects& a_fx, RE::TESObjectREFR& a_target, Phase a_phase, float a_duration)
	{
		if (!g_hasEffects || g_dryRun || a_fx.phase == a_phase) return;
		// Keep one spatial loop across body phases, and remove only shaders owned by our ESP.
		const auto previous = a_fx.phase;
		if (previous == Phase::off) a_fx.reduced = FullEffects() >= g_fullEffects;
		const auto visuals = a_fx.reduced ? g_visuals.Reduced() : g_visuals;
		if (a_fx.shader) StopShaders(a_target.GetHandle());
		a_fx.shader = false;
		a_fx.phase = a_phase;
		if (a_phase == Phase::smolder) StopSound(a_fx.sound);
		visuals.Play(previous, a_phase, a_duration, [&](Shader id, float duration) {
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

	bool IsFire(const RE::MagicItem* a_item)
	{
		return a_item && std::ranges::any_of(a_item->effects, [](const RE::Effect* e) {
			return e && e->baseEffect && e->baseEffect->data.resistVariable == RE::ActorValue::kResistFire &&
			       (e->baseEffect->IsHostile() || e->baseEffect->IsDetrimental());
		});
	}

	// What the player is holding against a body right now. A single firebolt or a lowered torch never counts.
	cremation::Source HeldFire(RE::PlayerCharacter& a_player)
	{
		if (g_ignition.spells) {
			for (const auto hand : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand }) {
				const auto* caster = a_player.GetMagicCaster(hand);
				if (caster && caster->currentSpell && caster->state == RE::MagicCaster::State::kCasting &&
					caster->currentSpell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration &&
					IsFire(caster->currentSpell)) return cremation::Source::spell;
			}
		}
		if (g_ignition.torch && a_player.IsBlocking()) {
			const auto* object = a_player.GetEquippedObject(true);
			const auto* light = object ? object->As<RE::TESObjectLIGH>() : nullptr;
			if (light && light->CanBeCarried()) return cremation::Source::torch;
		}
		return cremation::Source::none;
	}

	void Light(RE::Actor& a_body, cremation::Source a_source, int a_seconds)
	{
		if (const auto kept = Kept(&a_body); !kept.empty()) {
			Tell(std::format("{} is kept ({}).", a_body.GetName(), kept));
			return;
		}
		if (a_body.IsInWater()) {
			SKSE::log::info("in water, not lit: [{:08X}]", a_body.GetFormID());
			return;
		}
		g_lit[a_body.GetFormID()] = { a_body.GetHandle(), a_source, a_seconds };
		Tell(std::format("{} catches fire ({}).", a_body.GetName(), cremation::SourceName(a_source)));
		SKSE::log::info("lit [{:08X}] by {}, heat {} s", a_body.GetFormID(), cremation::SourceName(a_source), a_seconds);
	}

	bool IsBurning(const RE::Actor& a_body)
	{
		return g_lit.contains(a_body.GetFormID()) || std::ranges::any_of(g_piles, [&](const Pile& p) { return p.body.get().get() == &a_body; });
	}

	void Ignite(const std::vector<RE::NiPointer<RE::Actor>>& a_dead)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		std::vector<std::pair<RE::FormID, RE::FormID>> hits;
		{
			std::scoped_lock lock(g_hitLock);
			hits.swap(g_newHits);
		}
		g_hits.Tick();
		if (!player || (!g_ignition.inCombat && player->IsInCombat())) {
			g_hold = {};
			g_hits = {};
			return;
		}
		for (const auto& [id, weapon] : hits) {
			const auto body = std::ranges::find_if(a_dead, [&](const auto& a) { return a->GetFormID() == id; });
			if (body == a_dead.end() || IsBurning(**body)) continue;
			for (const bool left : { false, true }) {
				const auto* entry = player->GetEquippedEntryData(left);
				const auto* held = entry && entry->object && entry->object->GetFormID() == weapon ? entry->object->As<RE::TESObjectWEAP>() : nullptr;
				if (!held || !(IsFire(entry->GetEnchantment()) || IsFire(held->formEnchanting))) continue;
				if (g_hits.Add(id, g_ignition.hits)) Light(**body, cremation::Source::weapon, g_ignition.weaponSeconds);
				break;
			}
		}

		const auto  source = HeldFire(*player);
		const auto* camera = RE::PlayerCamera::GetSingleton();
		RE::Actor*  target = nullptr;
		if (source != cremation::Source::none && camera && camera->cameraRoot) {
			const auto& eye = camera->cameraRoot->world;
			const float reach = source == cremation::Source::torch ? 190.f : 500.f;
			float       best = 60.f;
			for (const auto& actor : a_dead) {
				if (IsBurning(*actor)) continue;
				const auto* spine = actor->GetNodeByName("NPC Spine1 [Spn1]");
				const auto  ref = actor->GetPosition();
				for (const auto& point : { ref, spine ? spine->world.translate : ref }) {
					if (point.GetDistance(player->GetPosition()) > reach) continue;
					const auto  d = point - eye.translate;
					const float miss = cremation::RayMiss(d.x, d.y, d.z, eye.rotate.entry[0][1], eye.rotate.entry[1][1], eye.rotate.entry[2][1]);
					if (miss >= 0.f && miss < best) { best = miss; target = actor.get(); }
				}
			}
			bool unused = false;
			if (target && !player->HasLineOfSight(target, unused)) target = nullptr;
		}
		const auto id = target ? target->GetFormID() : 0;
		if (id && (id != g_hold.body || source != g_hold.source))
			SKSE::log::info("holding {} on [{:08X}]", cremation::SourceName(source), id);
		if (g_hold.Feed(id, source, g_ignition.hold))
			Light(*target, source, source == cremation::Source::torch ? g_ignition.torchSeconds : g_ignition.spellSeconds);
	}

	class HitSink final : public RE::BSTEventSink<RE::TESHitEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
		{
			if (a_event && a_event->target && a_event->cause && a_event->cause->IsPlayerRef()) {
				const auto* body = a_event->target->As<RE::Actor>();
				if (body && body->IsDead()) {
					std::scoped_lock lock(g_hitLock);
					if (g_newHits.size() < 32) g_newHits.emplace_back(body->GetFormID(), a_event->source);
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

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

		Ignite(dead);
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
			const auto lit = g_lit.find(id);
			const bool alight = lit != g_lit.end() && lit->second.handle == handle;
			if (!best && !alight) continue;
			const auto where = !best ? std::format("{} [{:08X}] alight", actor->GetName(), id) :
				std::format("{} [{:08X}] and {} [{:08X}], {:.0f} units away, height {:+.0f}",
				actor->GetName(), id, best->rule->model, best->ref, bestFlat, c.z - best->pos.z);
			if (!inside && !alight) {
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
			if (entered && !b.reported && inside) SKSE::log::info("on fire: {}", where);
			b.fire = inside ? best->ref : id;
			const auto kept = Kept(actor.get());
			if (!kept.empty() || !g_pile || !g_flames) {
				StopEffects(b.effects, ObjectHandle(handle));
				if (!b.reported && !kept.empty()) Tell(std::format("{} is kept ({}).", actor->GetName(), kept));
				b.heat = {};
				b.fire = 0;
				b.reported = true;
				b.protectedBody = true;
				g_lit.erase(id);
				continue;
			}
			if (b.protectedBody) {
				b.protectedBody = false;
				b.reported = false;
			}
			if (b.reported) continue;
			const int missed = b.heat.away;
			int delay = !inside ? lit->second.seconds : best->rule->seconds >= 0 ? best->rule->seconds : g_seconds;
			if (inside && alight) delay = std::min(delay, lit->second.seconds);
			const auto phase = b.heat.Contact(delay, alight);
			if (missed)
				SKSE::log::info("resumed [{:08X}] at {} s after {} missed scans", id, b.heat.seconds, missed);
			if (phase == Phase::engulf) {
				b.reported = true;
				if (g_dryRun) {
					Tell(std::format("{} would burn now.", actor->GetName()));
				} else if (Burn(actor.get())) {
					// Without a fire under it, the pile stays where the body lies.
					auto p = inside ? PlanPile(actor.get(), *best) : Pile{ handle, {}, ref, false };
					g_lit.erase(id);
					SetPhase(b.effects, *actor, Phase::engulf, g_burnSeconds);
					p.effects = std::exchange(b.effects, {});
					g_piles.push_back(std::move(p));
					g_placing = true;
					Tell(std::format("{} burns.", actor->GetName()));
					SKSE::log::info("  [{:08X}] sent to the script", id);
					g_bodies.erase(id);  // The pending pile now owns this body and its effects.
				} else {
					g_lit.erase(id);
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
		// A lit body that left the loaded area goes out.
		std::erase_if(g_lit, [&](const auto& l) { return !onFire.contains(l.first); });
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
		g_lit.clear();
		g_hold = {};
		g_hits = {};
		{
			std::scoped_lock lock(g_hitLock);
			g_newHits.clear();
		}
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
		SKSE::log::info("ignition: torch {} spells {} weapons {} in combat {} hold {} s", g_ignition.torch, g_ignition.spells,
			g_ignition.weapons, g_ignition.inCombat, g_ignition.hold);
		if (g_ignition.weapons) {
			static HitSink sink;
			if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) events->AddEventSink(&sink);
		}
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
