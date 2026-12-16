#include "BirdFlocks/BirdFlocks.hlsli"
#include "Common/FrameBuffer.hlsli"
#include "Common/SharedData.hlsli"

struct Bird
{
	float3 Position;
	float Size;
	float3 Forward;
	float WingAngle;
	float Roll;
	float Shade;
	float Alpha;
	float Pad;
};

StructuredBuffer<Bird> Birds : register(t0);

static const float2 QuadCorners[6] = { float2(-1, 0), float2(1, 0), float2(-1, 1), float2(-1, 1), float2(1, 0), float2(1, 1) };

// two wings and a body, six vertices each
BirdFlocks::VertexOutput main(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID)
{
	Bird bird = Birds[instanceID];
	float2 corner = QuadCorners[vertexID % 6];
	uint part = vertexID / 6;

	float3 side = normalize(cross(float3(0, 0, 1), bird.Forward));
	float3 up = cross(bird.Forward, side);
	float2 roll;
	sincos(bird.Roll, roll.x, roll.y);
	float3 rolledSide = side * roll.y + up * roll.x;
	float3 rolledUp = up * roll.y - side * roll.x;

	// keep far birds a pixel wide and fade them instead
	float viewDepth = max(mul(FrameBuffer::CameraViewProj, float4(bird.Position, 1)).w, 1e-3);
	float pixelWorld = 2.0 * viewDepth / (abs(FrameBuffer::CameraProj[1][1]) * SharedData::BufferDim.y * FrameBuffer::DynamicResolutionParams1.y);
	float size = max(bird.Size, pixelWorld * 2.0);
	float footprint = bird.Size / size;

	BirdFlocks::VertexOutput output;
	float3 offset = bird.Forward * corner.x * size * BirdFlocks::LengthScale;
	if (part < 2) {
		float2 wing;
		sincos(bird.WingAngle, wing.x, wing.y);
		float wingSide = part == 0 ? 1.0 : -1.0;
		float3 span = rolledSide * wingSide * wing.y + rolledUp * wing.x;
		offset += span * corner.y * size;
		output.Normal = rolledUp * wing.y - rolledSide * wingSide * wing.x;
		output.Shape = float3(corner, 0.0);
	} else {
		float3 across = cross(normalize(bird.Position), bird.Forward);
		float acrossLength = length(across);
		across = acrossLength > 1e-3 ? across / acrossLength : rolledSide;
		float bodySpan = corner.y * 2.0 - 1.0;
		offset += across * bodySpan * size * BirdFlocks::BodyWidth;
		output.Normal = rolledUp;
		output.Shape = float3(corner.x, bodySpan, 1.0);
	}
	output.WorldPosition = bird.Position + offset;
	output.Position = mul(FrameBuffer::CameraViewProj, float4(output.WorldPosition, 1));
	output.ShadeAlpha = float2(bird.Shade, bird.Alpha * footprint * footprint);
	return output;
}
