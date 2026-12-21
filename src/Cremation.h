#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <system_error>

namespace cremation
{
	// Numeric values also identify phases in the diagnostic log.
	enum class Phase { off, heat, kindle, burn, engulf, cool, smolder };
	enum class Shader : std::size_t { smoke, kindling, flames, sparks, glow, embers, flare, count };

	inline constexpr unsigned kMaxSounds = 3;

	constexpr float PhaseVolume(Phase phase)
	{
		switch (phase) {
		case Phase::heat: return 0.15f;
		case Phase::kindle: return 0.32f;
		case Phase::burn: return 0.58f;
		case Phase::engulf: return 0.90f;
		case Phase::cool: return 0.24f;
		default: return 0.f;
		}
	}

	constexpr float StartVolume(unsigned playing, float volume, float gain)
	{
		return playing < kMaxSounds ? volume * gain / kMaxSounds : 0.f;
	}

	// "6s" in a fire rule: whole seconds of heating at that fire. -1 when the text is anything else.
	inline int HeatOption(std::string_view text)
	{
		int value{};
		const auto* end = text.data() + text.size();
		const auto  result = std::from_chars(text.data(), end, value);
		if (result.ec != std::errc{} || result.ptr + 1 != end || *result.ptr != 's' || value < 0) return -1;
		return std::min(value, 86400);
	}

	struct Heating {
		int seconds = 0;
		int away = 0;
		Phase phase = Phase::off;

		// A lit body has caught fire already, so it skips the smoke-only phase.
		Phase Contact(int delay, bool lit = false)
		{
			if (phase == Phase::engulf) return phase;
			// Neither first contact nor returning from a gap earns a full second.
			if (phase != Phase::off && !away) ++seconds;
			away = 0;
			if (seconds >= delay) phase = Phase::engulf;
			else if (seconds * 2 >= delay) phase = Phase::burn;
			else if (lit || seconds * 5 >= delay) phase = Phase::kindle;
			else phase = Phase::heat;
			return phase;
		}

		Phase Miss()
		{
			if (phase == Phase::off || phase == Phase::engulf) return phase;
			if (++away == 3) *this = {};
			else phase = Phase::smolder;
			return phase;
		}
	};

	enum class Source { none, torch, spell, weapon };

	constexpr const char* SourceName(Source source)
	{
		switch (source) {
		case Source::torch: return "torch";
		case Source::spell: return "fire spell";
		case Source::weapon: return "fire weapon";
		default: return "nothing";
		}
	}

	// A torch or spell must stay on the same body for the whole time. Any gap or change starts over.
	struct Hold {
		std::uint32_t body = 0;
		Source source = Source::none;
		int seconds = 0;

		bool Feed(std::uint32_t target, Source with, int needed)
		{
			if (!target || with == Source::none) {
				*this = {};
				return false;
			}
			if (target != body || with != source) *this = { target, with, 0 };
			else ++seconds;
			if (seconds < needed) return false;
			*this = {};
			return true;
		}
	};

	// Hits with a fire weapon on one body. They count together only when each follows the last closely.
	struct Hits {
		std::uint32_t body = 0;
		int count = 0;
		int idle = 0;

		void Tick() { if (body && ++idle > 5) *this = {}; }

		bool Add(std::uint32_t target, int needed)
		{
			if (target != body) *this = { target, 0, 0 };
			idle = 0;
			if (++count < needed) return false;
			*this = {};
			return true;
		}
	};

	// Distance of a point from the line of sight. Negative when the point is behind the viewer.
	inline float RayMiss(float px, float py, float pz, float dx, float dy, float dz)
	{
		const float along = px * dx + py * dy + pz * dz;
		if (along <= 0.f) return -1.f;
		return std::hypot(px - along * dx, py - along * dy, pz - along * dz);
	}

	struct Visuals {
		bool progressive = true;
		bool smoke = true;
		bool embers = true;
		bool glow = true;
		float coolingSeconds = 10.f;
		int quality = 2;

		// Used once enough bodies already burn with every effect.
		Visuals Reduced() const
		{
			Visuals v = *this;
			v.smoke = v.embers = false;
			return v;
		}

		bool Cool() const { return quality > 0 && coolingSeconds > 0.f; }

		template <class Apply>
		void Play(Phase previous, Phase phase, float duration, Apply apply) const
		{
			if (phase == previous || (!progressive && phase != Phase::cool)) return;
			const bool sparks = embers && quality == 2;
			switch (phase) {
			case Phase::heat:
				if (smoke) apply(Shader::smoke, duration);
				break;
			case Phase::kindle:
			case Phase::burn:
				apply(phase == Phase::kindle || quality == 0 ? Shader::kindling : Shader::flames, duration);
				if (smoke && quality > 0) apply(Shader::smoke, duration);
				if (sparks) apply(Shader::sparks, phase == Phase::kindle ? 0.45f : duration);
				break;
			case Phase::engulf:
				if (sparks && duration > 0.f) apply(Shader::flare, std::min(duration, 1.25f));
				break;
			case Phase::cool:
				if (!Cool()) break;
				if (smoke && quality == 2) apply(Shader::smoke, std::min(0.45f, duration));
				if (glow) apply(Shader::glow, duration);
				if (sparks) apply(Shader::embers, duration);
				break;
			case Phase::smolder:
				if (smoke) apply(Shader::smoke, 0.55f);
				if (sparks && (previous == Phase::kindle || previous == Phase::burn))
					apply(Shader::embers, 1.f);
				break;
			default: break;
			}
		}
	};

	// Remember actual destinations, including detours around furniture. The player
	// can walk around the fire between burns, so an angle index alone is ambiguous.
	struct PileSpots {
		struct Point { float x, y, z; };
		static constexpr float angles[] = { 35.f, -35.f, 85.f, -85.f, 135.f, -135.f, 180.f };
		std::array<Point, std::size(angles)> recent{};
		std::size_t used = 0;
		std::size_t next = 0;

		template <class Ground>
		Point Choose(Point fire, float direction, float distance, Ground ground)
		{
			Point best = fire;
			float bestSpace = -1.f;
			bool foundFloor = false;
			for (const float degrees : angles) {
				const float angle = direction + degrees * 0.017453293f;
				Point spot{ fire.x + std::cos(angle) * distance, fire.y + std::sin(angle) * distance, fire.z };
				float space = 2.f * distance;
				for (std::size_t i = 0; i < used; ++i) {
					if (used == recent.size() && i == next) continue;
					space = std::min(space, std::hypot(spot.x - recent[i].x, spot.y - recent[i].y));
				}
				if (foundFloor && space <= bestSpace) continue;
				const float z = ground(spot);
				const bool floor = std::abs(z - fire.z) <= 40.f;
				if (!floor && (foundFloor || space <= bestSpace)) continue;
				spot.z = z + 4.f;
				best = spot;
				bestSpace = space;
				foundFloor = floor;
				if (floor && space >= distance * 0.7f) break;
			}
			recent[next] = best;
			next = (next + 1) % recent.size();
			used = std::min(used + 1, recent.size());
			return best;
		}
	};
}
