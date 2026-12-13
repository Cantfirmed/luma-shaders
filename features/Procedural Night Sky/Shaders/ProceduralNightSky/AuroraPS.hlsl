#include "Common/ColorManagement.hlsli"
#include "Common/FrameBuffer.hlsli"
#include "Common/PreExposure.hlsli"
#include "Common/SharedData.hlsli"
#include "ProceduralNightSky/ProceduralNightSky.hlsli"

Texture2D<float> SceneDepth : register(t0);
#if defined(AURORA_UPSCALE)
Texture2D<float4> HalfAurora : register(t1);
#endif

SamplerState LinearSampler : register(s0);

#if defined(EXP_HEIGHT_FOG)
#	define SampColorSampler LinearSampler
#	include "ExponentialHeightFog/ExponentialHeightFog.hlsli"
#endif

#if defined(PHYSICAL_SKY)
#	include "PhysicalSky/Common.hlsli"
#endif

#if defined(PHYSICAL_SKY) || defined(EXP_HEIGHT_FOG)
#	include "Common/ViewMedium.hlsli"
#endif

float3 GetViewDirection(float2 uv)
{
	float4 viewPoint = mul(FrameBuffer::CameraViewProjInverse, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.5, 1.0));
	return normalize(viewPoint.xyz / viewPoint.w);
}

#if defined(AURORA_HALF_RES)
// The bare aurora, black where none of the 4x4 scene pixels that filter from this one show sky
float4 main(float4 position : SV_POSITION) : SV_Target0
{
	float2 scenePosition = position.xy * 2.0;
	float2 sceneSize;
	SceneDepth.GetDimensions(sceneSize.x, sceneSize.y);
	float2 depthUV = scenePosition / sceneSize;
	float4 farthest = max(max(SceneDepth.Gather(LinearSampler, depthUV, int2(-1, -1)), SceneDepth.Gather(LinearSampler, depthUV, int2(1, -1))), max(SceneDepth.Gather(LinearSampler, depthUV, int2(-1, 1)), SceneDepth.Gather(LinearSampler, depthUV, int2(1, 1))));
	float3 view = GetViewDirection(FrameBuffer::GetDynamicResolutionUnadjustedScreenPosition(scenePosition * SharedData::BufferDim.zw));
	float3 aurora = 0.0;
	[branch] if (any(farthest >= 0.999997) && view.z > 0.0)
		aurora = ProceduralNightSky::EvaluateAurora(view);
	return float4(aurora, 0.0);
}
#else
float4 main(float4 position : SV_POSITION) : SV_Target0
{
	float depth = SceneDepth.Load(int3(position.xy, 0));
	bool isSky = depth >= 0.999997;
	if (!isSky)
		discard;

	float2 uv = FrameBuffer::GetDynamicResolutionUnadjustedScreenPosition(position.xy * SharedData::BufferDim.zw);
	float3 view = GetViewDirection(uv);
	if (view.z <= 0.0)
		discard;

#	if defined(AURORA_UPSCALE)
	float2 halfSize;
	HalfAurora.GetDimensions(halfSize.x, halfSize.y);
	float3 aurora = HalfAurora.SampleLevel(LinearSampler, position.xy * 0.5 / halfSize, 0).xyz;
#	else
	float3 aurora = ProceduralNightSky::EvaluateAurora(view);
#	endif

	// The aurora sits above the atmosphere, so it takes the same losses as the stars and moons
	float3 transmittance = 1.0;
#	if defined(PHYSICAL_SKY) || defined(EXP_HEIGHT_FOG)
	if (SharedData::PostWaterComposite)
		transmittance = ViewMedium::SampleViewMedium(view, uv, LinearSampler, true).transmittance;
#	endif
#	if defined(PHYSICAL_SKY)
	if (SharedData::physSkyData.enabled)
		transmittance *= PhysSky::SampleViewCelestialTr(view, LinearSampler);
#	endif
	aurora = ColorManagement::SceneColor::ScaleByLinear(aurora, transmittance);

	return float4(PreExposure::Encode(aurora), 0.0);
}
#endif
