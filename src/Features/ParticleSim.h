#pragma once

#include "Buffer.h"

#pragma warning(push)
#pragma warning(disable: 4324)

struct ParticleSim : Feature
{
	virtual inline std::string GetName() override { return "Particle Simulation"; }
	virtual std::string GetDisplayName() override { return T("feature.particle_sim.name", "Particle Simulation"); }
	virtual inline std::string GetShortName() override { return "ParticleSim"; }
	virtual inline std::string_view GetShaderDefineName() override { return "PARTICLE_SIM"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kSky; }

	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.particle_sim.description", "GPU particles for the world: bird flocks in the sky, seed puffs, fireflies and pollen over grass, and dust motes in the sunlight indoors."),
			{ T("feature.particle_sim.key_feature_1", "Distant flocks crossing the sky in formation or circling high up"),
				T("feature.particle_sim.key_feature_2", "Dust motes hanging in the shafts of sunlight that Interior Sun lets through windows"),
				T("feature.particle_sim.key_feature_3", "Fireflies blinking over grass on calm, dry nights"),
				T("feature.particle_sim.key_feature_4", "Pollen drifting over grass and meadows on dry days, catching the light"),
				T("feature.particle_sim.key_feature_5", "Seed puffs floating over grassland on the breeze, day and night") } };
	}

	enum class LeafKind : uint32_t
	{
		SeedPuff = 3,
		Firefly = 4,
		Pollen = 5,
		Bird = 10,
		Mote = 11
	};

	struct Settings
	{
		bool Enabled = true;
		float BirdIntensity = 0.5f;
		float DustMoteIntensity = 0.6f;
		float FireflyIntensity = 0.5f;
		float FireflyBrightness = 1.0f;
		bool FirefliesWarmMonthsOnly = false;
		float PollenIntensity = 0.4f;
		float SeedPuffIntensity = 0.4f;
		float AmbientDistance = 900.0f;
	};

	struct alignas(16) Particle
	{
		float3 Position;
		float Age;
		float3 Velocity;
		float Lifetime;
		float3 Color;
		float Size;
		uint Type;
		float GroundZ;
		float Growth;
		float Opacity;
		float4 Extra;
	};
	static_assert(sizeof(Particle) == 80);

	struct alignas(16) SpawnEvent
	{
		float3 Position;
		uint LeafSlot;
		float2 Forward;
		uint LeafCount;
		uint LeafKind;
		uint Seed;
		float Clearance;
		float2 LandSlope;
		float WaterZ;
		float Pad[3];
	};
	static_assert(sizeof(SpawnEvent) == 64);

	struct Mover
	{
		RE::NiPoint3 Position;
		RE::NiPoint3 Velocity;
		float Radius;
		float Height;
	};

	static constexpr uint32_t kMaxMovers = 16;

	struct alignas(16) FrameData
	{
		float4 FogNearColor;
		float4 FogFarColor;
		float4 FogParams;
		float DeltaTime;
		uint EventCount;
		uint LeafMax;
		float RenderHeight;
		uint FrameFlags;
		float Time;
		float2 Wind;
		float LeafWind;
		float FireflyBrightness;
		uint MoverCount;
		float Pad;
		float4 Movers[kMaxMovers * 2];
	};
	static_assert(sizeof(FrameData) == 608);

	Settings settings;

	virtual void SetupResources() override;
	virtual void ClearShaderCache() override;
	virtual void PostPostLoad() override;
	virtual void GameReset() override
	{
		clearRequested = true;
		hasLastCamera = false;
		activeUntil = -1000.0f;
		seedPuffsUntil = -1000.0f;
		movers.clear();
		wildlifeWorld = nullptr;
		wildlifeAllowed = true;
	}
	virtual void DrawSettings() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;

	void Render(RE::BSShaderAccumulator* a_accumulator);

private:
	float GetBirdActivity();
	bool IsWildlifeWorld();
	void BuildBirdEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime);
	void BuildMoteEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime);
	void BuildFireflyEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime);
	void BuildPollenEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime);
	void BuildSeedPuffEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime);
	float NextRandom();
	void AddMover(RE::Actor* a_actor, const RE::NiPoint3& a_cameraPosition, float a_reach);
	void BuildMovers(const RE::NiPoint3& a_cameraPosition);
	bool SampleGrass(RE::NiPoint3& a_point, float a_waterLimit, float& o_waterZ, float& o_grass);
	bool ProbeGrass(const RE::NiPoint3& a_cameraPosition, float a_near, float a_far, bool a_sqrtReach, float a_waterLimit, RE::NiPoint3& o_point, float& o_waterZ, float2& o_slope, float& o_grass);
	float GetGrassCover(RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_position);
	float ClassifyGrassTexture(RE::TESLandTexture* a_texture);
	uint32_t ReserveLeafSlots(uint32_t a_count);
	uint32_t ReserveSeedPuffSlots(uint32_t a_count);
	uint32_t GetParticleRange() const;
	FrameData BuildFrameData(float a_deltaTime, uint32_t a_eventCount) const;
	void Dispatch(float a_deltaTime, bool a_clear);

	ID3D11ComputeShader* GetSpawnCS();
	ID3D11ComputeShader* GetSimulateCS();
	ID3D11VertexShader* GetParticleVS();
	ID3D11PixelShader* GetParticlePS();

	std::vector<SpawnEvent> frameEvents;
	float birdBudget = 0.0f;
	float moteBudget = 0.0f;
	float fireflyBudget = 0.0f;
	float pollenBudget = 0.0f;
	float seedPuffBudget = 0.0f;
	float seedPuffAllowance = 0.0f;
	std::vector<Mover> movers;
	std::unordered_map<RE::BGSTextureSet*, float> grassTextureCache;
	const RE::TESWorldSpace* wildlifeWorld = nullptr;
	bool wildlifeAllowed = true;

	eastl::unique_ptr<Buffer> particleBuffer;
	eastl::unique_ptr<Buffer> eventBuffer;
	eastl::unique_ptr<ConstantBuffer> frameConstants;

	winrt::com_ptr<ID3D11SamplerState> linearSampler;
	winrt::com_ptr<ID3D11BlendState> blendState;
	winrt::com_ptr<ID3D11RasterizerState> rasterizerState;
	winrt::com_ptr<ID3D11DepthStencilState> depthStencilState;

	winrt::com_ptr<ID3D11ComputeShader> spawnCS;
	winrt::com_ptr<ID3D11ComputeShader> simulateCS;
	winrt::com_ptr<ID3D11VertexShader> particleVS;
	winrt::com_ptr<ID3D11PixelShader> particlePS;
	bool shaderCompileFailed = false;

	uint32_t nextLeafSlot = 0;
	uint32_t nextSeedPuffSlot = 0;
	uint32_t eventSeed = 0x1234567u;
	float simulationTime = 0.0f;
	float activeUntil = -1000.0f;
	float seedPuffsUntil = -1000.0f;
	RE::NiPoint3 lastCameraPosition;
	bool hasLastCamera = false;
	bool clearRequested = true;
	uint32_t lastRenderedFrame = UINT32_MAX;
};

#pragma warning(pop)
