#include "ParticleSim/Common.hlsli"

RWStructuredBuffer<ParticleSim::Particle> Particles : register(u0);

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
	}

	Particles[index] = particle;
}
