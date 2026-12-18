Texture2D<float> DepthTexture : register(t0);

struct PS_INPUT
{
	float4 pos : SV_POSITION;
	float2 txcoord0 : TEXCOORD0;
};

float main(PS_INPUT input) : SV_Target
{
	return DepthTexture.Load(int3(input.pos.xy, 0));
}
