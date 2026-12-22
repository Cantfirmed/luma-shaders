#ifndef __TREE_INSTANCING_HLSLI__
#define __TREE_INSTANCING_HLSLI__

namespace TreeInstancing
{
	cbuffer Instances : register(b3)
	{
		float4 Rows[4096];
	};

	cbuffer InstanceChunk : register(b8)
	{
		uint FirstVisible;
	};

	Buffer<uint> VisibleInstances : register(t121);

	struct UtilityInstance
	{
		float4x4 Clip;
		float4 TreeParams;
	};

	UtilityInstance LoadUtility(uint instanceID)
	{
#if defined(TREE_ANIM)
		const uint first = instanceID * 5;
#else
		const uint first = instanceID * 4;
#endif
		UtilityInstance instance;
		instance.Clip = float4x4(Rows[first], Rows[first + 1], Rows[first + 2], Rows[first + 3]);
#if defined(TREE_ANIM)
		const float4 wind = Rows[first + 4];
		instance.TreeParams = float4(wind.x, 1, wind.z, 1);
#else
		instance.TreeParams = 0;
#endif
		return instance;
	}

	struct LightingInstance
	{
		float3x4 World;
		float3x4 PreviousWorld;
		float4x4 Clip;
		float4 TreeParams;
		float2 WindTimers;
		float3x4 TextureProj;
	};

	LightingInstance LoadLighting(uint instanceID)
	{
		if (FirstVisible)
			instanceID = VisibleInstances[FirstVisible - 1 + instanceID];
#if defined(PROJECTED_UV)
		const uint first = instanceID * 12;
#else
		const uint first = instanceID * 9;
#endif
		const float4 previous = Rows[first + 7];
		const float4 wind = Rows[first + 8];

		LightingInstance instance;
		instance.World = float3x4(Rows[first], Rows[first + 1], Rows[first + 2]);
		instance.PreviousWorld = float3x4(
			float4(instance.World[0].xyz, previous.x),
			float4(instance.World[1].xyz, previous.y),
			float4(instance.World[2].xyz, previous.z));
		instance.Clip = float4x4(Rows[first + 3], Rows[first + 4], Rows[first + 5], Rows[first + 6]);
		instance.TreeParams = float4(0, 1, previous.w, 1);
		instance.WindTimers = wind.xy;
#if defined(PROJECTED_UV)
		instance.TextureProj = float3x4(Rows[first + 9], Rows[first + 10], Rows[first + 11]);
#else
		instance.TextureProj = (float3x4)0;
#endif
		return instance;
	}
}

#endif  // __TREE_INSTANCING_HLSLI__
