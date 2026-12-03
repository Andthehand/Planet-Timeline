#pragma once
#include "camera.h"
#include <Device.h>
#include <ImGui/ImGuiRenderer.h>
#include <RenderGraph/TransientResourcePool.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

class Renderer {
public:
	enum class FrameResult {
		Rendered,
		Skipped,
		Failed,
	};

	~Renderer();

	bool Initialize(RealRHI::DebugCallback debugCallback);
	void ProcessEvent(const SDL_Event& event);
	void Update(float deltaSeconds);
	FrameResult RenderFrame();

private:
	void InitImGui();

	void DrawImGui();
	bool DrawFrame(const RealRHI::FrameContext& frame);

	struct Vertex {
		glm::vec3 position;
	};
	struct Mesh {
		std::vector<Vertex> vertices;
		std::vector<uint32_t> indices;
	};
	Mesh CreateSpherifiedCube(uint32_t subdivisions);
	bool LoadTexture(const std::filesystem::path& path, RealRHI::TextureFormat format,
		RealRHI::Ref<RealRHI::Texture>& texture);
	bool LoadPoliticalMap(const std::filesystem::path& images);
	void SelectRegion(uint32_t country, uint32_t subdivision);
private:
	RealRHI::DebugCallback m_DebugCallback = nullptr;
	// Resources are destroyed before their device, after GPU work has finished.
	std::unique_ptr<RealRHI::Device> m_Device;
	std::unique_ptr<RealRHI::TransientResourcePool> m_TransientResources;
	RealRHI::Ref<RealRHI::Window> m_Window;
	RealRHI::Ref<RealRHI::Swapchain> m_Swapchain;

	ImGuiContext* m_ImGuiContext = nullptr;
	RealRHI::ImGuiRenderer m_ImGui;

	float m_HeightScale = 0.02f;
	float m_HeightPow = 0.5f;
	RealRHI::Ref<RealRHI::Texture> m_Heightmap;
	RealRHI::Ref<RealRHI::Texture> m_ColorMap;
	RealRHI::Ref<RealRHI::Sampler> m_MapSampler;
	RealRHI::Ref<RealRHI::Texture> m_BorderMap;
	RealRHI::Ref<RealRHI::Texture> m_RegionMap;
	RealRHI::Ref<RealRHI::Sampler> m_RegionSampler;

	struct Subdivision {
		uint32_t country = 0;
		std::string name;
	};
	std::vector<std::string> m_Countries;
	std::vector<Subdivision> m_Subdivisions;
	std::optional<glm::vec2> m_PendingClick;
	uint32_t m_SelectedCountry = 0;
	uint32_t m_SelectedSubdivision = 0;

	Camera m_Camera;
	RealRHI::Ref<RealRHI::Shader> m_Shader;
	RealRHI::Ref<RealRHI::Buffer> m_VertexBuffer;
	RealRHI::Ref<RealRHI::Buffer> m_IndexBuffer;
};
