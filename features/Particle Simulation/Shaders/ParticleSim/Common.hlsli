#ifndef __PARTICLE_SIM_COMMON_HLSLI__
#define __PARTICLE_SIM_COMMON_HLSLI__

namespace ParticleSim
{
	static const uint TypeLeaf = 7;
	static const uint FlagResting = 0x200u;
	static const uint FlagFloating = 0x400u;
	static const uint FlagSeedPuff = 0x800u;
	static const uint FlagFluff = 0x1000u;
	static const uint FlagFirefly = 0x2000u;
	static const uint FlagPollen = 0x4000u;
	static const uint FlagPerched = 0x10000u;
	static const uint FlagBird = 0x100000u;
	static const uint FlagMote = 0x200000u;

	static const uint LeafKindSeedPuff = 3;
	static const uint LeafKindFirefly = 4;
	static const uint LeafKindPollen = 5;
	static const uint LeafKindBird = 10;
	static const uint LeafKindMote = 11;

	static const float LeafLift = 0.5;
	static const float SeedPuffLifetime = 40.0;
	static const float SeedPuffRestTime = 3.0;
	static const uint MaxMovers = 16;

	static const uint FrameFlagWetness = 1u << 0;
	static const uint FrameFlagSnowCover = 1u << 1;
	static const uint FrameFlagFog = 1u << 2;

	struct Particle
	{
		float3 Position;
		float Age;
		float3 Velocity;
		float Lifetime;
		float3 Color;
		float Size;
		uint Type;
		float GroundZ;
		float Growth;
		float Opacity;
		float4 Extra;
	};

	struct SpawnEvent
	{
		float3 Position;
		uint LeafSlot;
		float2 Forward;
		uint LeafCount;
		uint LeafKind;
		uint Seed;
		float Clearance;
		float2 LandSlope;
		float WaterZ;
		float3 Pad;
	};

	cbuffer ParticleFrame : register(b0)
	{
		float4 FogNearColor;
		float4 FogFarColor;
		float4 FogParams;
		float DeltaTime;
		uint EventCount;
		uint LeafMax;
		float RenderHeight;
		uint FrameFlags;
		float Time;
		float2 Wind;
		float LeafWind;
		float FireflyBrightness;
		uint MoverCount;
		float FramePad;
		float4 Movers[MaxMovers * 2];
	};

	float Hash(uint seed)
	{
		seed ^= seed >> 16;
		seed *= 0x7feb352du;
		seed ^= seed >> 15;
		seed *= 0x846ca68bu;
		seed ^= seed >> 16;
		return float(seed) * (1.0 / 4294967296.0);
	}

	float Hash(uint seed, uint salt)
	{
		return Hash(seed * 0x9E3779B9u + salt * 0x85EBCA6Bu + 0x68E31DA4u);
	}

	float FireflyFlash(float seed, float clusterSeed, float time, out uint kind)
	{
		bool synced = frac(clusterSeed * 7.77) < 0.4;
		float pick = frac((synced ? clusterSeed : seed) * 13.37);
		kind = pick < 0.5 ? 0u : (pick < 0.8 ? 1u : 2u);
		if (synced && kind == 2u) {
			kind = 0u;
		}
		float own = frac(seed * 5.3);
		float period = kind == 2u ? lerp(4.0, 7.0, own) : lerp(3.0, 6.0, synced ? frac(clusterSeed * 3.1) : own);
		float offset = synced ? frac(clusterSeed * 9.7) + (frac(seed * 29.1) - 0.5) * 0.1 : frac(seed * 29.1);
		float t = frac(time / period + offset) * period;
		float single = smoothstep(0.0, 0.06, t) * (1.0 - smoothstep(0.3, 0.75, t));
		float blink = max(smoothstep(0.0, 0.04, t) * (1.0 - smoothstep(0.08, 0.2, t)), smoothstep(0.32, 0.36, t) * (1.0 - smoothstep(0.4, 0.55, t)));
		float swell = sin(saturate(t / 1.8) * 3.14159265);
		float glow = 0.55 * swell * sqrt(swell);
		return kind == 0u ? single : (kind == 1u ? blink : glow);
	}

	float LeafSurfaceZ(Particle particle)
	{
		float ground = particle.GroundZ + dot(particle.Extra.xy, particle.Position.xy);
		return max(ground, particle.Extra.z) + LeafLift;
	}

	float SeedPuffSurfaceZ(Particle particle, out bool water)
	{
		if (particle.Type & FlagPerched) {
			water = false;
			return particle.Extra.z + LeafLift;
		}
		float ground = particle.GroundZ + dot(particle.Extra.xy, particle.Position.xy);
		water = particle.Extra.z > ground;
		return max(ground, particle.Extra.z) + LeafLift;
	}

	float SeedPuffAirborneAge(Particle particle)
	{
		return (particle.Type & FlagResting) ? particle.Velocity.z : particle.Age;
	}

	float SeedPuffYaw(Particle particle, float seed)
	{
		return seed * 6.28318530718 + SeedPuffAirborneAge(particle) * particle.Growth * 0.15;
	}
}

#endif
