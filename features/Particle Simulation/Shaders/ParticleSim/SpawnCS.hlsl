#include "Common/ColorManagement.hlsli"
#include "Common/FrameBuffer.hlsli"
#include "Common/Math.hlsli"
#include "Common/SharedData.hlsli"
#include "ParticleSim/Common.hlsli"

#if defined(SKYLIGHTING)
#	define SKYLIGHTING_PROBE_REGISTER t2
#	include "Skylighting/Skylighting.hlsli"
#endif

StructuredBuffer<ParticleSim::SpawnEvent> Events : register(t0);
Texture2D<float> SnowMapTexture : register(t1);

RWStructuredBuffer<ParticleSim::Particle> Particles : register(u0);

SamplerState LinearSampler : register(s0);

groupshared uint gsLeafCount;

float GetSkyOcclusion(float3 positionWS, float3 normal)
{
#if defined(SKYLIGHTING)
	sh2 skylightingSH = Skylighting::Sample(positionWS, normal);
	return saturate(SphericalHarmonics::Unproject(skylightingSH, float3(0.0, 0.0, 1.0)));
#else
	return 1.0;
#endif
}

float EvaluateSnowCover(float3 absolutePosition, float3 normal, float skyOcclusion)
{
#if defined(SNOW_COVER)
	if (!(ParticleSim::FrameFlags & ParticleSim::FrameFlagSnowCover)) {
		return 0.0;
	}

	float2 uv = absolutePosition.xy * SharedData::snowCoverSettings.mapScale + SharedData::snowCoverSettings.mapOffset;
	float heightThreshold = absolutePosition.z - SharedData::snowCoverSettings.SnowHeightOffset + (SnowMapTexture.SampleLevel(LinearSampler, uv, 0) - 0.5) * SharedData::snowCoverSettings.mapZscale;
	float environment = (heightThreshold + SharedData::snowCoverSettings.SeasonalAltitude) / max(SharedData::snowCoverSettings.BlendSmoothness, 1.0);
	float weather = SharedData::snowCoverSettings.TimeSnowing;
	weather = clamp(weather * max(SharedData::snowCoverSettings.minAngle, normal.z), -1.0, 1.0);
	float amount = saturate(max(environment, weather));
	float skylight = smoothstep(0.0, 0.75, skyOcclusion);
	return saturate(skylight * amount * smoothstep(SharedData::snowCoverSettings.minAngle, SharedData::snowCoverSettings.maxAngle, normal.z));
#else
	return 0.0;
#endif
}

float EvaluateWetness(float3 normal, float skyOcclusion)
{
	if (!(ParticleSim::FrameFlags & ParticleSim::FrameFlagWetness)) {
		return 0.0;
	}
	float minWetnessAngle = saturate(max(SharedData::wetnessEffectsSettings.MinRainWetness, normal.z));
	float rainWetness = SharedData::wetnessEffectsSettings.Wetness * minWetnessAngle * SharedData::wetnessEffectsSettings.MaxRainWetness;
	return saturate(rainWetness * saturate(skyOcclusion * 2.0));
}

uint PlanGroundLife(ParticleSim::SpawnEvent spawn, uint kind)
{
	float3 normal = normalize(float3(-spawn.LandSlope, 1.0));
	float skyOcclusion = GetSkyOcclusion(spawn.Position - FrameBuffer::CameraPosAdjust.xyz + float3(0.0, 0.0, 8.0), normal);
	float snowWeight = smoothstep(0.3, 0.7, EvaluateSnowCover(spawn.Position, normal, skyOcclusion));
	float keep = 1.0 - snowWeight;
	if (kind == ParticleSim::LeafKindSeedPuff) {
		keep *= 1.0 - smoothstep(0.15, 0.6, EvaluateWetness(normal, skyOcclusion));
	}
	return min((uint)round(spawn.LeafCount * keep), spawn.LeafCount);
}

[numthreads(64, 1, 1)] void main(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID) {
	uint eventIndex = groupID.x;
	uint localIndex = threadID.x;
	bool valid = eventIndex < ParticleSim::EventCount && ParticleSim::LeafMax != 0;
	ParticleSim::SpawnEvent spawn = (ParticleSim::SpawnEvent)0;
	if (valid) {
		spawn = Events[eventIndex];
	}
	uint kind = spawn.LeafKind & 0xFFu;
	if (localIndex == 0u) {
		if (kind == ParticleSim::LeafKindFirefly || kind == ParticleSim::LeafKindPollen || kind == ParticleSim::LeafKindSeedPuff) {
			gsLeafCount = PlanGroundLife(spawn, kind);
		} else {
			gsLeafCount = spawn.LeafCount;
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (!valid || localIndex >= gsLeafCount)
		return;

	uint slot = (spawn.LeafSlot + localIndex) % ParticleSim::LeafMax;
	uint seed = spawn.Seed * 0x2C1B3C6Du + localIndex * 0x297A2D39u + 0x51u;
	float r0 = ParticleSim::Hash(seed, 0);
	float r2 = ParticleSim::Hash(seed, 2);
	float r3 = ParticleSim::Hash(seed, 3);
	float r4 = ParticleSim::Hash(seed, 4);
	float r5 = ParticleSim::Hash(seed, 5);
	float r6 = ParticleSim::Hash(seed, 6);
	float r7 = ParticleSim::Hash(seed, 7);
	float r8 = ParticleSim::Hash(seed, 8);

	float angle = r0 * Math::TAU;
	float2 radial = float2(cos(angle), sin(angle));

	float3 plane = float3(spawn.LandSlope, spawn.Position.z - dot(spawn.LandSlope, spawn.Position.xy));
	if (kind == ParticleSim::LeafKindBird) {
		float2 heading = spawn.Forward;
		float2 side = float2(-heading.y, heading.x);

		ParticleSim::Particle bird = (ParticleSim::Particle)0;
		bird.Lifetime = lerp(36.0, 48.0, ParticleSim::Hash(spawn.Seed, 91u));
		bird.Color = Color::Albedo(ColorManagement::DiffuseToWorking(float3(0.05, 0.045, 0.04) * lerp(0.7, 1.3, r7)));
		bird.Size = lerp(26.0, 34.0, r8) * (ParticleSim::Hash(spawn.Seed, 92u) < 0.3 ? 1.5 : 1.0);
		bird.Type = ParticleSim::TypeLeaf | ParticleSim::FlagBird;
		bird.GroundZ = spawn.Position.z;
		bird.Opacity = 1.0;
		if (spawn.Clearance > 0.5) {
			float radius = lerp(250.0, 700.0, r2);
			float turn = ParticleSim::Hash(spawn.Seed, 93u) < 0.5 ? -1.0 : 1.0;
			float3 centre = spawn.Position + float3(0.0, 0.0, lerp(-200.0, 200.0, r3));
			bird.Position = centre + float3(radial * radius, 0.0);
			bird.Growth = turn * lerp(300.0, 420.0, r4) / radius;
			bird.Velocity = float3(float2(-radial.y, radial.x) * bird.Growth * radius, 0.0);
			bird.Extra = float4(centre, radius);
		} else {
			float row = float((localIndex + 1u) / 2u);
			float wing = (localIndex & 1u) ? 1.0 : -1.0;
			float spacing = lerp(70.0, 110.0, ParticleSim::Hash(spawn.Seed, 94u));
			float2 offset = (side * wing * 0.75 - heading) * row * spacing + (float2(r2, r3) - 0.5) * spacing * 0.6;
			bird.Position = spawn.Position + float3(offset, (r5 - 0.5) * 60.0);
			bird.Velocity = float3(heading * lerp(420.0, 560.0, ParticleSim::Hash(spawn.Seed, 95u)), 0.0);
		}
		Particles[slot] = bird;
	} else if (kind == ParticleSim::LeafKindMote) {
		float hover = lerp(15.0, spawn.Clearance, r3);
		ParticleSim::Particle mote = (ParticleSim::Particle)0;
		mote.Position = spawn.Position + float3(radial * sqrt(r2) * 220.0, hover);
		mote.Velocity = float3(radial * lerp(0.3, 1.2, r4), lerp(-0.4, 0.4, r5));
		mote.Lifetime = lerp(10.0, 18.0, r6);
		mote.Color = Color::Albedo(ColorManagement::DiffuseToWorking(lerp(float3(0.85, 0.8, 0.72), float3(0.95, 0.93, 0.88), r7)));
		mote.Size = lerp(0.1, 0.2, r8);
		mote.Type = ParticleSim::TypeLeaf | ParticleSim::FlagPollen | ParticleSim::FlagFluff | ParticleSim::FlagMote;
		mote.GroundZ = spawn.Position.z;
		mote.Growth = hover;
		mote.Opacity = 0.8;
		Particles[slot] = mote;
	} else if (kind == ParticleSim::LeafKindFirefly) {
		float3 fireflyPosition = spawn.Position + float3(radial * sqrt(r2) * 90.0, 0.0);
		float fireflyGround = max(plane.z + dot(plane.xy, fireflyPosition.xy), spawn.WaterZ);
		float hover = lerp(8.0, spawn.Clearance, r3 * r3);
		fireflyPosition.z = fireflyGround + hover;

		ParticleSim::Particle firefly = (ParticleSim::Particle)0;
		firefly.Position = fireflyPosition;
		firefly.Velocity = float3(radial * lerp(5.0, 15.0, r4), lerp(-3.0, 3.0, r5));
		firefly.Lifetime = lerp(10.0, 18.0, r6);
		firefly.Color = lerp(float3(0.62, 1.0, 0.18), float3(1.0, 0.72, 0.2), r7 * r7) * 2.4;
		firefly.Size = lerp(0.7, 1.1, r8);
		firefly.Type = ParticleSim::TypeLeaf | ParticleSim::FlagFirefly;
		firefly.GroundZ = plane.z;
		firefly.Growth = hover;
		firefly.Opacity = 0.0;
		firefly.Extra = float4(plane.xy, spawn.WaterZ, 0.0);
		Particles[slot] = firefly;
	} else if (kind == ParticleSim::LeafKindPollen) {
		float3 pollenPosition = spawn.Position + float3(radial * sqrt(r2) * 160.0, 0.0);
		float pollenGround = max(plane.z + dot(plane.xy, pollenPosition.xy), spawn.WaterZ);
		float hover = lerp(10.0, spawn.Clearance, r3 * r3);
		pollenPosition.z = pollenGround + hover;

		ParticleSim::Particle pollen = (ParticleSim::Particle)0;
		pollen.Position = pollenPosition;
		pollen.Velocity = float3(ParticleSim::Wind * ParticleSim::LeafWind * 0.3 + radial * lerp(1.0, 4.0, r4), lerp(-1.0, 1.0, r5));
		pollen.Lifetime = lerp(8.0, 14.0, r6);
		pollen.Color = Color::Albedo(ColorManagement::DiffuseToWorking(lerp(float3(0.95, 0.9, 0.62), float3(1.0, 0.96, 0.8), r7)));
		pollen.Size = lerp(0.25, 0.45, r8);
		pollen.Type = ParticleSim::TypeLeaf | ParticleSim::FlagPollen | ParticleSim::FlagFluff;
		pollen.GroundZ = plane.z;
		pollen.Growth = hover;
		pollen.Opacity = 0.9;
		pollen.Extra = float4(plane.xy, spawn.WaterZ, 0.0);
		Particles[slot] = pollen;
	} else if (kind == ParticleSim::LeafKindSeedPuff) {
		float2 wind = ParticleSim::Wind * ParticleSim::LeafWind;
		float3 seedPuffPosition = spawn.Position + float3(radial * sqrt(r2) * 120.0, 0.0);
		seedPuffPosition.z = max(plane.z + dot(plane.xy, seedPuffPosition.xy), spawn.WaterZ) + lerp(15.0, 110.0, r3);

		ParticleSim::Particle seedPuff = (ParticleSim::Particle)0;
		seedPuff.Position = seedPuffPosition;
		seedPuff.Velocity = float3(wind * lerp(0.6, 1.0, r4) + radial * lerp(0.0, 8.0, r5), lerp(-4.0, 6.0, r6));
		seedPuff.Lifetime = ParticleSim::SeedPuffLifetime;
		seedPuff.Color = Color::Albedo(ColorManagement::DiffuseToWorking(lerp(float3(0.86, 0.84, 0.76), float3(0.92, 0.90, 0.86), r7)));
		seedPuff.Size = lerp(1.1, 1.9, ParticleSim::Hash(seed, 9));
		seedPuff.Type = ParticleSim::TypeLeaf | ParticleSim::FlagSeedPuff | ParticleSim::FlagFluff;
		seedPuff.GroundZ = plane.z;
		seedPuff.Growth = lerp(4.5, 10.0, r6) * (r4 < 0.5 ? -1.0 : 1.0);
		seedPuff.Opacity = 1.0;
		seedPuff.Extra = float4(plane.xy, spawn.WaterZ, 0.0);
		Particles[slot] = seedPuff;
	}
}
