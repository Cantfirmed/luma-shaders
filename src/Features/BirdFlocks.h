#pragma once

#include "Buffer.h"

// flock timing and wing shape from InTheBottle's Bottled-Shaders (GPL-3.0)
struct BirdFlocks : Feature
{
	struct Settings
	{
		bool Enabled = true;
		float Amount = 1.0f;
	};

	Settings settings;

	virtual bool IsCore() const override { return true; }
	virtual inline std::string GetName() override { return "Bird Flocks"; }
	virtual std::string GetDisplayName() override { return T("feature.bird_flocks.name", "Bird Flocks"); }
	virtual inline std::string GetShortName() override { return "BirdFlocks"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kSky; }

	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return {
			T("feature.bird_flocks.description", "Small flocks of birds cross the sky in fair weather."),
			{ T("feature.bird_flocks.key_feature_1", "Busiest around sunrise and sunset, quieter by day, gone at night"),
				T("feature.bird_flocks.key_feature_2", "Flocks circle overhead or cross in formation"),
				T("feature.bird_flocks.key_feature_3", "Stay away in rain, snow and storm winds") }
		};
	}

	virtual void SetupResources() override;
	virtual void ClearShaderCache() override;
	virtual void PostPostLoad() override;
	virtual void Reset() override;
	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;

	void Render(RE::BSShaderAccumulator* a_accumulator);

private:
	static constexpr uint32_t kMaxFlocks = 8;
	static constexpr uint32_t kMaxFlockBirds = 22;

	struct Bird
	{
		float2 offset;  // along and across, or radius and angle when circling
		float height = 0.0f;
		float seed = 0.0f;
		float shade = 1.0f;
		float turn = 0.0f;  // rad/s, 0 in formation
	};

	struct Flock
	{
		float3 origin;
		float2 heading;
		float speed = 0.0f;
		float size = 0.0f;
		float age = 0.0f;
		float life = 0.0f;
		bool summoned = false;  // from the debug button, ignores hour and weather
		std::vector<Bird> birds;
	};

	// mirrors BirdVS.hlsl
	struct BirdInstance
	{
		float3 position;
		float size;
		float3 forward;
		float wingAngle;
		float roll;
		float shade;
		float alpha;
		float pad;
	};
	static_assert(sizeof(BirdInstance) == 48);

	struct alignas(16) FogData
	{
		float4 params;  // near / range, 1 / range, power, clamp
		float4 nearColor;
		float4 farColor;
	};
	STATIC_ASSERT_ALIGNAS_16(FogData);

	static float GetActivity();
	static FogData GetFogData();

	void SpawnFlock(const float3& a_camera, bool a_summoned);
	float NextRandom();
	float NextRandom(float a_min, float a_max);
	uint32_t GatherInstances(const float3& a_camera);

	ID3D11VertexShader* GetVertexShader();
	ID3D11PixelShader* GetPixelShader();
	void Draw(uint32_t a_count);

	std::vector<Flock> flocks;
	std::vector<BirdInstance> instances;
	float3 lastCamera;
	float budget = 0.0f;
	uint32_t randomState = 0x9E3779B9u;
	uint32_t lastRenderedFrame = UINT32_MAX;
	bool spawnRequested = false;
	bool shaderCompileFailed = false;

	std::unique_ptr<StructuredBuffer> instanceBuffer;
	std::unique_ptr<ConstantBuffer> fogBuffer;
	winrt::com_ptr<ID3D11BlendState> blendState;
	winrt::com_ptr<ID3D11RasterizerState> rasterizerState;
	winrt::com_ptr<ID3D11DepthStencilState> depthStencilState;
	winrt::com_ptr<ID3D11SamplerState> linearSampler;
	winrt::com_ptr<ID3D11VertexShader> vertexShader;
	winrt::com_ptr<ID3D11PixelShader> pixelShader;
};
