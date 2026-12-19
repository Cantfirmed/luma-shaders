#include "Common/ColorManagement.hlsli"
#include "Common/FrameBuffer.hlsli"
#include "Common/Math.hlsli"
#include "ParticleSim/Common.hlsli"

StructuredBuffer<ParticleSim::Particle> Particles : register(t0);

struct VS_OUTPUT
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
	nointerpolation float4 Color : COLOR0;
	float3 WorldPosition : POSITION1;
	float4 FogParam : COLOR1;
	nointerpolation uint Type : TEXCOORD1;
	nointerpolation float Seed : TEXCOORD2;
	nointerpolation float Softness : TEXCOORD3;
	float ViewDepth : TEXCOORD4;
	float2 SphereCoord : TEXCOORD5;
	nointerpolation float3 Normal : NORMAL0;
};

float4 GetFogParam(float3 positionWS)
{
	if (!(ParticleSim::FrameFlags & ParticleSim::FrameFlagFog))
		return 0.0;
	float distanceFactor = saturate(length(positionWS) * ParticleSim::FogParams.y - ParticleSim::FogParams.x);
	float fogFactor = distanceFactor > 0.0 ? min(ParticleSim::FogParams.w, exp2(ParticleSim::FogParams.z * log2(distanceFactor))) : 0.0;
	return float4(lerp(ColorManagement::SRGBToWorking(ParticleSim::FogNearColor.xyz), ColorManagement::SRGBToWorking(ParticleSim::FogFarColor.xyz), fogFactor), fogFactor);
}

VS_OUTPUT main(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID)
{
	VS_OUTPUT output = (VS_OUTPUT)0;
	output.Position = float4(2.0, 2.0, 2.0, 1.0);

	ParticleSim::Particle particle = Particles[instanceID];
	if (particle.Lifetime <= 0.0 || (particle.Type & 0xFFu) != ParticleSim::TypeLeaf)
		return output;

	bool bird = (particle.Type & ParticleSim::FlagBird) != 0;
	bool firefly = (particle.Type & ParticleSim::FlagFirefly) != 0;

	float seed = ParticleSim::Hash(instanceID, asuint(particle.GroundZ));
	float3 up = float3(0.0, 0.0, 1.0);

	float2 corner = float2(vertexID & 1u, vertexID >> 1u) * 2.0 - 1.0;
	float3 center = particle.Position - FrameBuffer::CameraPosAdjust.xyz;
	float centerDepth = max(mul(FrameBuffer::CameraViewProj, float4(center, 1.0)).w, 1.0);
	float pixelWorld = 2.0 * centerDepth / max(abs(FrameBuffer::CameraProj[1][1]) * ParticleSim::RenderHeight, 1.0);
	float minHalfSize = pixelWorld * 0.6;
	float halfLength = bird ? particle.Size * 0.6 : particle.Size;
	float halfWidth = particle.Size;
	if (firefly) {
		halfLength *= 6.0;
		halfWidth *= 6.0;
	}
	float footprint = saturate(halfLength / minHalfSize) * saturate(halfWidth / minHalfSize);
	halfLength = max(halfLength, minHalfSize);
	halfWidth = max(halfWidth, minHalfSize);

	float3 lengthAxis = FrameBuffer::ViewToWorld(float3(1.0, 0.0, 0.0), false);
	float3 widthAxis = FrameBuffer::ViewToWorld(float3(0.0, 1.0, 0.0), false);
	float3 normal = -normalize(center);
	float2 puff = corner;
	if (firefly) {
		float3 motion = particle.Velocity - normal * dot(particle.Velocity, normal);
		float speed = length(motion);
		float streak = 0.0;
		if (speed > 1.0) {
			lengthAxis = motion / speed;
			widthAxis = cross(normal, lengthAxis);
			streak = min(speed * 0.045 / halfLength, 1.2);
			halfLength *= 1.0 + streak;
		}
		puff = float2(streak, particle.Opacity);
	}
	if (bird) {
		float planarSpeed = length(particle.Velocity.xy);
		lengthAxis = planarSpeed > 1e-3 ? float3(particle.Velocity.xy / planarSpeed, 0.0) : float3(1.0, 0.0, 0.0);
		widthAxis = cross(up, lengthAxis);
		float3 viewDirection = normalize(center);
		float3 facingAxis = cross(viewDirection, lengthAxis);
		float facingLength = length(facingAxis);
		if (facingLength > 0.2) {
			facingAxis *= (dot(facingAxis, widthAxis) < 0.0 ? -1.0 : 1.0) / facingLength;
			widthAxis = normalize(lerp(widthAxis, facingAxis, (1.0 - saturate(abs(viewDirection.z) * 3.0)) * 0.55));
		}
		normal = normalize(cross(lengthAxis, widthAxis));
		float beat = 0.5 + 0.5 * sin(particle.Age * lerp(20.0, 26.0, seed) + seed * 40.0);
		float flapping = particle.Extra.w > 0.0 ? smoothstep(0.6, 0.9, sin(particle.Age * 0.45 + seed * 17.0)) : 1.0;
		puff = float2(lerp(1.0, lerp(0.55, 1.0, beat), flapping), 0.0);
	}
	float3 positionWS = center + lengthAxis * corner.x * halfLength + widthAxis * corner.y * halfWidth;

	float fade = (1.0 - smoothstep(particle.Lifetime - 1.5, particle.Lifetime, particle.Age)) * smoothstep(0.0, 1.0, particle.Age);
	float distance = length(center);
	float farFade = 1.0 - smoothstep(3500.0, 5000.0, distance);
	if (bird) {
		fade = smoothstep(0.0, 3.0, particle.Age) * (1.0 - smoothstep(particle.Lifetime - 3.0, particle.Lifetime, particle.Age));
		farFade = 1.0 - smoothstep(9000.0, 12000.0, distance);
	}

	output.Position = mul(FrameBuffer::CameraViewProj, float4(positionWS, 1.0));
	output.ViewDepth = output.Position.w;
	output.TexCoord = corner;
	output.SphereCoord = puff;
	output.Color = float4(particle.Color, particle.Opacity * fade * footprint * smoothstep(8.0, 48.0, output.Position.w) * farFade);
	if (firefly) {
		float3 tint = particle.Color;
		if (particle.Extra.w > 1.5) {
			tint = float3(0.35, 1.0, 0.6) * 2.4;
		}
		float fadeInOut = smoothstep(0.0, 1.5, particle.Age) * (1.0 - smoothstep(particle.Lifetime - 1.5, particle.Lifetime, particle.Age));
		output.Color = float4(tint * (0.02 + particle.Opacity) * ParticleSim::FireflyBrightness, fadeInOut * footprint * (1.0 - smoothstep(3500.0, 5000.0, distance)));
	}
	output.WorldPosition = positionWS;
	output.Type = particle.Type;
	output.Seed = seed;
	output.Softness = firefly ? 2.0 : (bird ? 40.0 : 0.4);
	output.Normal = normal;
	output.FogParam = GetFogParam(positionWS);
	return output;
}
