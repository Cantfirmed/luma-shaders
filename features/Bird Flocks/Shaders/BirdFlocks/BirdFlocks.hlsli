#ifndef BIRD_FLOCKS_HLSLI
#define BIRD_FLOCKS_HLSLI

namespace BirdFlocks
{
	static const float LengthScale = 0.6;     // of the wing length
	static const float BodyWidth = 0.1;       // of the wing length
	static const float DepthSoftness = 40.0;  // units
	static const float3 Feather = float3(0.05, 0.045, 0.04);

	struct VertexOutput
	{
		float4 Position : SV_POSITION;
		float3 WorldPosition : TEXCOORD0;
		float3 Normal : TEXCOORD1;
		float3 Shape : TEXCOORD2;  // quad xy, 1 for the body
		nointerpolation float2 ShadeAlpha : TEXCOORD3;
	};
}

#endif
