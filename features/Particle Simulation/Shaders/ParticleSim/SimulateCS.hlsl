#include "Common/FrameBuffer.hlsli"
#include "Common/SharedData.hlsli"
#include "ParticleSim/Common.hlsli"

RWStructuredBuffer<ParticleSim::Particle> Particles : register(u0);

#if defined(SKYLIGHTING)
#	include "Skylighting/Skylighting.hlsli"

Texture2D<float> ZenithDepth : register(t1);

bool GetOccluderDepth(float3 positionMS, out float occluderDepth)
{
	float gap;
	uint2 dims;
	const bool captured = Skylighting::SampleZenith(ZenithDepth, positionMS, gap, dims);
	occluderDepth = Skylighting::ZenithProject(positionMS).z - gap;
	return captured;
}

bool LandsOnRoof(float3 position, float previousZ, float surfaceZ, out float roofZ, out float2 roofSlope)
{
	roofZ = 0.0;
	roofSlope = 0.0;
	const float reach = 12.0;
	float3 relative = position - FrameBuffer::CameraPosAdjust.xyz;
	float centre;
	if (!GetOccluderDepth(relative, centre)) {
		return false;
	}
	float depth = Skylighting::ZenithProject(relative).z;
	float depthPerUnit = (Skylighting::ZenithProject(relative + float3(0.0, 0.0, 64.0)).z - depth) / 64.0;
	if (abs(depthPerUnit) < 1e-7) {
		return false;
	}
	roofZ = position.z + (centre - depth) / depthPerUnit;
	if (roofZ <= surfaceZ + 24.0 || previousZ < roofZ - 6.0 || position.z > roofZ + ParticleSim::LeafLift) {
		return false;
	}
	float east;
	float west;
	float north;
	float south;
	if (!GetOccluderDepth(relative + float3(reach, 0.0, 0.0), east) || !GetOccluderDepth(relative - float3(reach, 0.0, 0.0), west) || !GetOccluderDepth(relative + float3(0.0, reach, 0.0), north) || !GetOccluderDepth(relative - float3(0.0, reach, 0.0), south)) {
		return false;
	}
	float bumpiness = (abs(east + west - 2.0 * centre) + abs(north + south - 2.0 * centre)) / abs(depthPerUnit);
	roofSlope = float2(east - west, north - south) / depthPerUnit / (2.0 * reach);
	return bumpiness <= 10.0 && dot(roofSlope, roofSlope) <= 4.0;
}
#endif

void SimulateBird(inout ParticleSim::Particle particle, uint index)
{
	float deltaTime = ParticleSim::DeltaTime;
	float phase = ParticleSim::Hash(index, asuint(particle.GroundZ)) * 6.28318530718;
	if (particle.Extra.w > 0.0) {
		float2 offset = particle.Position.xy - particle.Extra.xy;
		float angle = atan2(offset.y, offset.x) + particle.Growth * deltaTime;
		float2 direction;
		sincos(angle, direction.y, direction.x);
		particle.Position = float3(particle.Extra.xy + direction * particle.Extra.w, particle.Extra.z + sin(particle.Age * 0.35 + phase) * 60.0);
		particle.Velocity = float3(float2(-direction.y, direction.x) * particle.Growth * particle.Extra.w, 0.0);
	} else {
		particle.Position += particle.Velocity * deltaTime;
		particle.Position.z += sin(particle.Age * 1.3 + phase) * 6.0 * deltaTime;
	}
}

void SimulateMote(inout ParticleSim::Particle particle, uint index)
{
	float deltaTime = ParticleSim::DeltaTime;
	float phase = ParticleSim::Hash(index, asuint(particle.GroundZ)) * 6.28318530718;
	float time = particle.Age;
	float drift = 0.25;
	float2 wander = float2(sin(time * 0.31 + phase * 1.7), cos(time * 0.27 + phase * 2.3)) * 5.0 * drift;
	float ground = particle.GroundZ + ParticleSim::LeafLift;
	float hoverZ = ground + particle.Growth + sin(time * 0.5 + phase) * 4.0 * drift;
	float climb = clamp((hoverZ - particle.Position.z) * 0.4, -8.0, 8.0) * drift;
	float3 target = float3(wander, climb);
	particle.Velocity = lerp(particle.Velocity, target, 1.0 - exp(-0.8 * deltaTime));
	particle.Position += particle.Velocity * deltaTime;
	particle.Position.z = max(particle.Position.z, ground + 2.0);
}

void SimulatePollen(inout ParticleSim::Particle particle, uint index)
{
	float deltaTime = ParticleSim::DeltaTime;
	float phase = ParticleSim::Hash(index, asuint(particle.GroundZ)) * 6.28318530718;
	float time = particle.Age;
	float2 wander = float2(sin(time * 0.31 + phase * 1.7), cos(time * 0.27 + phase * 2.3)) * 5.0;
	float ground = ParticleSim::LeafSurfaceZ(particle);
	float hoverZ = ground + particle.Growth + sin(time * 0.5 + phase) * 4.0;
	float climb = clamp((hoverZ - particle.Position.z) * 0.4, -8.0, 8.0);
	float3 target = float3(wander + ParticleSim::Wind * ParticleSim::LeafWind * 0.5, climb);
	particle.Velocity = lerp(particle.Velocity, target, 1.0 - exp(-0.8 * deltaTime));
	particle.Position += particle.Velocity * deltaTime;
	particle.Position.z = max(particle.Position.z, ground + 2.0);
}

void SimulateFirefly(inout ParticleSim::Particle particle, uint index)
{
	float deltaTime = ParticleSim::DeltaTime;
	float seed = ParticleSim::Hash(index, asuint(particle.GroundZ));
	float phase = seed * 6.28318530718;
	float time = particle.Age;
	uint kind;
	float flash = ParticleSim::FireflyFlash(seed, ParticleSim::Hash(asuint(particle.GroundZ)), ParticleSim::Time, kind);

	float pace = 0.45 + 0.55 * saturate(sin(time * 0.31 + phase * 2.9) * 1.5 + 0.5);
	float2 wander = float2(sin(time * 0.53 + phase * 1.7) + 0.5 * sin(time * 1.31 + phase * 4.1), cos(time * 0.47 + phase * 2.3) + 0.5 * sin(time * 1.13 + phase * 5.3)) * 22.0 * pace;
	float planarSpeed = length(particle.Velocity.xy);
	float2 heading = float2(1.0, 0.0);
	if (planarSpeed > 1e-3) {
		heading = particle.Velocity.xy / planarSpeed;
	}
	wander += heading * flash * (kind == 0u ? 18.0 : 8.0);
	float ground = ParticleSim::LeafSurfaceZ(particle);
	float hoverZ = ground + particle.Growth + sin(time * 0.8 + phase) * 8.0;
	float climb = clamp((hoverZ - particle.Position.z) * 0.8, -25.0, 25.0) + sin(time * 1.7 + phase * 3.0) * 6.0 + flash * (kind == 0u ? 26.0 : 6.0);
	float3 target = float3(wander + ParticleSim::Wind * ParticleSim::LeafWind * 0.15, climb);

	particle.Velocity = lerp(particle.Velocity, target, 1.0 - exp(-lerp(1.5, 4.0, flash) * deltaTime));
	particle.Position += particle.Velocity * deltaTime;
	particle.Position.z = max(particle.Position.z, ground + 2.0);
	particle.Opacity = flash;
	particle.Extra.w = (float)kind;
}

void RestSeedPuff(inout ParticleSim::Particle particle, float seed, float restTime, uint flags)
{
	particle.Velocity = float3(0.0, 0.0, particle.Age);
	particle.Type |= ParticleSim::FlagResting | flags;
	particle.Lifetime = min(particle.Lifetime, particle.Age + restTime * lerp(0.75, 1.25, frac(seed * 13.7)));
}

void SimulateSeedPuff(inout ParticleSim::Particle particle, uint index)
{
	float deltaTime = ParticleSim::DeltaTime;
	float seed = ParticleSim::Hash(index, asuint(particle.GroundZ));
	float2 wind = ParticleSim::Wind * ParticleSim::LeafWind;
	bool water;

	[branch] if (particle.Type & ParticleSim::FlagResting)
	{
		if (particle.Type & ParticleSim::FlagFloating) {
			particle.Velocity.xy = lerp(particle.Velocity.xy, wind * 0.12, 1.0 - exp(-0.8 * deltaTime));
			particle.Position.xy += particle.Velocity.xy * deltaTime;
		}
		particle.Position.z = ParticleSim::SeedPuffSurfaceZ(particle, water);
		return;
	}

	[loop] for (uint i = 0; i < ParticleSim::MoverCount; i++)
	{
		float4 moverPosition = ParticleSim::Movers[i * 2];
		float4 moverVelocity = ParticleSim::Movers[i * 2 + 1];
		float height = particle.Position.z - moverPosition.z;
		if (height < -24.0 || height > moverVelocity.w) {
			continue;
		}
		float moverSpeed = length(moverVelocity.xy);
		float2 moveDirection = moverVelocity.xy / moverSpeed;
		float2 side = float2(-moveDirection.y, moveDirection.x);
		float2 offset = particle.Position.xy - moverPosition.xy;
		float along = dot(offset, moveDirection);
		float across = dot(offset, side);
		float distance = length(float2(along < 0.0 ? along * 0.45 : along, across));
		if (distance >= moverPosition.w) {
			continue;
		}
		float weight = 1.0 - distance / moverPosition.w;
		float speedFactor = saturate((moverSpeed - 25.0) / 300.0);
		particle.Velocity.xy += (moverVelocity.xy * 0.8 - particle.Velocity.xy) * saturate(weight * deltaTime * 3.0);
		particle.Velocity.xy += side * sign(across) * weight * speedFactor * 90.0 * deltaTime;
		particle.Velocity.z += weight * speedFactor * 120.0 * deltaTime;
	}

	float time = ParticleSim::Time;
	float phase = seed * 6.28318530718;
	float windStrength = saturate(length(ParticleSim::Wind) / 60.0);
	float windSpeed = length(wind);
	float2 windDirection = float2(1.0, 0.0);
	if (windSpeed > 1e-3) {
		windDirection = wind / windSpeed;
	}
	float yaw = ParticleSim::SeedPuffYaw(particle, ParticleSim::Hash(index, asuint(particle.GroundZ) ^ 0x5bd1e995u));
	float2 slip = float2(-sin(yaw), cos(yaw)) * cos(particle.Age * abs(particle.Growth) + phase) * 4.0;
	float2 sway = float2(-windDirection.y, windDirection.x) * windStrength * 50.0 * sin(time * 1.3 + phase * 2.9);
	float updraft = windStrength * (90.0 * (0.6 * sin(time * 2.1 + phase * 3.7) + 0.4 * sin(time * 0.9 + phase * 1.3)) + 30.0) + 8.0 * sin(time * 1.1 + phase * 2.3) + 6.0;
	float3 eddy = float3(sin(time * 1.3 + phase * 1.7), sin(time * 1.7 + phase * 2.3), 0.4 * sin(time * 2.3 + phase * 3.1)) * 18.0;
	float3 target = float3(wind + slip + sway, updraft - 9.0) + eddy;
	particle.Velocity = lerp(particle.Velocity, target, 1.0 - exp(-1.6 * deltaTime));
	float previousZ = particle.Position.z;
	particle.Position += particle.Velocity * deltaTime;

	float surfaceZ = ParticleSim::SeedPuffSurfaceZ(particle, water);
	if (particle.Velocity.z > 0.0) {
		return;
	}
#if defined(SKYLIGHTING)
	float roofZ;
	float2 roofSlope;
	[branch] if (LandsOnRoof(particle.Position, previousZ, surfaceZ, roofZ, roofSlope))
	{
		particle.Position.z = roofZ + ParticleSim::LeafLift;
		particle.Extra.xyz = float3(roofSlope, roofZ);
		RestSeedPuff(particle, seed, ParticleSim::SeedPuffRestTime, ParticleSim::FlagPerched);
		return;
	}
#endif
	if (particle.Position.z <= surfaceZ) {
		particle.Position.z = surfaceZ;
		RestSeedPuff(particle, seed, ParticleSim::SeedPuffRestTime * (water ? 0.6 : 1.0), water ? ParticleSim::FlagFloating : 0u);
	}
}

[numthreads(64, 1, 1)] void main(uint3 dispatchID : SV_DispatchThreadID) {
	uint index = dispatchID.x;
	if (index >= ParticleSim::LeafMax)
		return;

	ParticleSim::Particle particle = Particles[index];
	if (particle.Lifetime <= 0.0)
		return;

	particle.Age += ParticleSim::DeltaTime;
	if (particle.Age >= particle.Lifetime || any(isnan(particle.Position))) {
		particle.Lifetime = 0.0;
		Particles[index] = particle;
		return;
	}

	if (particle.Type & ParticleSim::FlagBird) {
		SimulateBird(particle, index);
	} else if (particle.Type & ParticleSim::FlagMote) {
		SimulateMote(particle, index);
	} else if (particle.Type & ParticleSim::FlagFirefly) {
		SimulateFirefly(particle, index);
	} else if (particle.Type & ParticleSim::FlagPollen) {
		SimulatePollen(particle, index);
	} else if (particle.Type & ParticleSim::FlagSeedPuff) {
		SimulateSeedPuff(particle, index);
	}

	Particles[index] = particle;
}
