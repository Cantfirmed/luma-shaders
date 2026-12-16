#include "BirdFlocks/BirdFlocks.hlsli"
#include "Common/ColorManagement.hlsli"
#include "Common/FrameBuffer.hlsli"
#include "Common/Math.hlsli"
#include "Common/PreExposure.hlsli"
#include "Common/SharedData.hlsli"

Texture2D<float> SceneDepth : register(t0);
SamplerState LinearSampler : register(s0);
#define SampColorSampler LinearSampler

#if defined(IBL)
#	include "IBL/IBL.hlsli"
#endif

#if defined(EXP_HEIGHT_FOG)
#	include "ExponentialHeightFog/ExponentialHeightFog.hlsli"
#endif

#if defined(PHYSICAL_SKY)
#	include "PhysicalSky/Common.hlsli"
#endif

#if defined(PHYSICAL_SKY) || defined(EXP_HEIGHT_FOG)
#	include "Common/ViewMedium.hlsli"
#endif

#include "Common/ShadowSampling.hlsli"

cbuffer BirdFog : register(b0)
{
	float4 FogParams;
	float4 FogNearColor;
	float4 FogFarColor;
};

float GetCoverage(float3 shape)
{
	float thickness;
	float distance;
	if (shape.z < 0.5) {
		// swept wing
		float span = saturate(shape.y);
		float halfChord = 0.3 * sqrt(saturate(1.0 - span * span)) * (1.0 - 0.35 * span);
		float centre = 0.12 - 0.3 * span * sqrt(span);
		thickness = halfChord;
		distance = halfChord - abs(shape.x - centre);
	} else {
		float body = sqrt(saturate(1.0 - pow(abs((shape.x - 0.05) / 0.6), 2.0))) * 0.8;
		float tail = shape.x > -0.8 && shape.x < -0.3 ? 0.4 + 0.5 * saturate((-0.3 - shape.x) / 0.45) : 0.0;
		thickness = max(body, tail);
		distance = thickness - abs(shape.y);
	}
	float2 footprint = fwidth(shape.xy);
	float pixel = max(shape.z < 0.5 ? footprint.x : footprint.y, 1e-4);
	return saturate(distance / pixel + 0.5) * saturate(2.0 * thickness / pixel);
}

float4 main(BirdFlocks::VertexOutput input) : SV_Target0
{
	float coverage = GetCoverage(input.Shape) * input.ShadeAlpha.y;
	float sceneDepth = SharedData::GetScreenDepth(SceneDepth.Load(int3(input.Position.xy, 0)));
	coverage *= saturate((sceneDepth - input.Position.w) / BirdFlocks::DepthSoftness);
	if (coverage <= 0.0)
		discard;

	float3 position = input.WorldPosition;
	float viewDistance = length(position);
	float3 viewDirection = position / viewDistance;
	float2 screenUV = FrameBuffer::GetDynamicResolutionUnadjustedScreenPosition(input.Position.xy * SharedData::BufferDim.zw);

	float3 normal = normalize(input.Normal);
	normal = dot(normal, viewDirection) > 0.0 ? -normal : normal;
	float3 sunlight = ShadowSampling::GetDirectionalLighting();
#if defined(PHYSICAL_SKY)
	if (SharedData::physSkyData.enabled) {
		sunlight *= PhysSky::SampleDirLightTr(LinearSampler);
		sunlight *= PhysSky::GetDirlightTransmittance(position + FrameBuffer::CameraPosAdjust.xyz, LinearSampler, true);
	}
#endif
	float3 light = (ShadowSampling::GetAmbientLighting(position) + sunlight * (0.15 + 0.85 * saturate(dot(normal, SharedData::DirLightDirection.xyz)))) * Color::EffectLightingScale;
	float3 color = ColorManagement::LinearToScene(BirdFlocks::Feather * input.ShadeAlpha.x) * light;

#if defined(PHYSICAL_SKY)
	if (SharedData::physSkyData.enabled)
		color = PhysSky::CompositeAerialPerspective(color, viewDirection, input.Position.xy, screenUV, viewDistance, LinearSampler);
#endif

	bool composeMedium = false;
#if defined(PHYSICAL_SKY) || defined(EXP_HEIGHT_FOG)
	composeMedium = SharedData::PostWaterComposite;
	if (composeMedium) {
		const ViewAtmosphere::Medium medium = ViewMedium::SampleViewMedium(position, screenUV, LinearSampler);
		color = ColorManagement::SceneColor::ScaleAndAddLinear(color, medium.transmittance, medium.luminance);
	}
#endif
	if (!composeMedium) {
		// same fog as Effect.hlsl
		float fogDistance = saturate(viewDistance * FogParams.y - FogParams.x);
		float fogFactor = fogDistance > 0.0 ? min(FogParams.w, pow(fogDistance, FogParams.z)) : 0.0;
		float3 fogColor = lerp(ColorManagement::SRGBToWorking(FogNearColor.xyz), ColorManagement::SRGBToWorking(FogFarColor.xyz), fogFactor);
#if defined(IBL)
		if (SharedData::iblSettings.EnableIBL)
			fogColor = ImageBasedLighting::GetFogIBLColor(fogColor, position);
#endif
#if defined(EXP_HEIGHT_FOG)
		if (SharedData::exponentialHeightFogSettings.enabled) {
			float4 heightFog = ExponentialHeightFog::GetExponentialHeightFog(position, FrameBuffer::CameraPosAdjust.xyz, fogColor, float4(screenUV, input.Position.z, 1));
			if (!ExponentialHeightFog::ShouldDisableVanillaFog())
				color = lerp(color, fogColor, fogFactor);
			color = lerp(color, heightFog.xyz, heightFog.w);
		} else
#endif
			color = lerp(color, fogColor, fogFactor);
	}

	return float4(PreExposure::Encode(color) * coverage, coverage);
}
