#include "renderer.h"

#include <FrameContext.h>
#include <RenderGraph/RenderGraph.h>

#include <SDL3/SDL.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <utility>

using namespace RealRHI;
Renderer::~Renderer() {
	if (m_Device) {
		m_Device->WaitIdle();
	}

	m_ImGui.Shutdown();
	if (m_ImGuiContext) {
		ImGui::DestroyContext(m_ImGuiContext);
	}
}

bool Renderer::Initialize(RealRHI::DebugCallback debugCallback) {
	m_DebugCallback = debugCallback;
	const char* basePath = SDL_GetBasePath();
	if (!basePath) {
		std::cerr << "Failed to locate application shaders: " << SDL_GetError() << '\n';
		return false;
	}

	const DeviceDesc desc{
		.applicationName = "PlanetTimeline",
		.shaderDirectory = std::filesystem::path(basePath) / "shaders",
#ifndef NDEBUG
		.enableDebug = true,
		.enableValidationLayers = true,
#endif
		.debugCallback = debugCallback,
	};

	if (Device::Create(desc, m_Device) != Result::Success ||
		m_Device->CreateWindow({
			.title = "PlanetTimeline - WASD: fly | Arrow keys: look",
			.width = 960, 
			.height = 640
		}, m_Window) != Result::Success ||
		m_Device->CreateSwapchain({.window = m_Window.Raw()}, m_Swapchain) != Result::Success ||
		m_Device->CreateShader({.moduleName = "planet"}, m_Shader) != Result::Success) {
		std::cerr << "Failed to initialize planet rendering.\n";

		return false;
	}

	m_TransientResources = std::make_unique<TransientResourcePool>(*m_Device);

	const auto images = std::filesystem::path(basePath) / "images";
	if (!LoadTexture(images / "World Height.jpg", TextureFormat::R8_UNorm, m_Heightmap) ||
		!LoadTexture(images / "Earth Topo.jpg", TextureFormat::RGBA8_SRGB, m_ColorMap) ||
		!LoadPoliticalMap(images) ||
		m_Device->CreateSampler({
			.addressU = SamplerAddressMode::Repeat,
			.addressV = SamplerAddressMode::ClampToEdge
		}, m_MapSampler) != Result::Success) {
		return false;
	}

	Mesh mesh = CreateSpherifiedCube(2048);
	m_Device->CreateBuffer({
		.size = mesh.vertices.size() * sizeof(mesh.vertices[0]),
		.usage = BufferUsage::Vertex,
		.memoryUsage = MemoryUsage::CPUToGPU,
		.initialData = mesh.vertices.data(),
		.debugName = "Sphere vertex buffer",
	}, m_VertexBuffer);
	m_Device->CreateBuffer({
		.size = mesh.indices.size() * sizeof(mesh.indices[0]),
		.usage = BufferUsage::Index,
		.memoryUsage = MemoryUsage::CPUToGPU,
		.initialData = mesh.indices.data(),
		.debugName = "Sphere index buffer",
	}, m_IndexBuffer);

	InitImGui();

	return true;
}

void Renderer::ProcessEvent(const SDL_Event& event) {
	m_ImGui.ProcessEvent(event);
	if (event.type != SDL_EVENT_MOUSE_BUTTON_DOWN || event.button.button != SDL_BUTTON_LEFT ||
		ImGui::GetIO().WantCaptureMouse) {
		return;
	}

	uint32_t width = 0;
	uint32_t height = 0;
	if (m_Window->GetSize(width, height) == Result::Success &&
		event.button.x >= 0.0f && event.button.x < static_cast<float>(width) &&
		event.button.y >= 0.0f && event.button.y < static_cast<float>(height)) {
		// SDL window coordinates can differ from the framebuffer size on high-DPI displays.
		m_PendingClick = glm::vec2(event.button.x / static_cast<float>(width),
			event.button.y / static_cast<float>(height));
	}
}

void Renderer::Update(float deltaSeconds) {
	if (ImGui::GetIO().WantCaptureKeyboard || !m_Window->HasInputFocus() || m_Window->IsMinimized()) {
		return;
	}

	const bool* keys = SDL_GetKeyboardState(nullptr);
	m_Camera.Update(
		static_cast<float>(keys[SDL_SCANCODE_W]) - static_cast<float>(keys[SDL_SCANCODE_S]),
		static_cast<float>(keys[SDL_SCANCODE_D]) - static_cast<float>(keys[SDL_SCANCODE_A]),
		static_cast<float>(keys[SDL_SCANCODE_UP]) - static_cast<float>(keys[SDL_SCANCODE_DOWN]),
		deltaSeconds);
}

Renderer::FrameResult Renderer::RenderFrame() {
	if (m_Window->IsMinimized()) {
		return FrameResult::Skipped;
	}

	const FrameContext frame = m_Swapchain->BeginFrame();
	DrawImGui();
	return DrawFrame(frame) ? FrameResult::Rendered : FrameResult::Failed;
}

void Renderer::InitImGui() {
	IMGUI_CHECKVERSION();
	m_ImGuiContext = ImGui::CreateContext();
	ImGui::StyleColorsDark();
	if (m_ImGui.Initialize(*m_Device) != Result::Success ||
		m_ImGui.InitializePlatform(*m_Window) != Result::Success) {
		std::cerr << "Failed to initialize ImGui.\n";
	}

	// Keep the controls in the application's main window.
	ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
}

void Renderer::DrawImGui() {
	m_ImGui.NewFrame();
	ImGui::NewFrame();
	ImGui::SetNextWindowPos({ 16, 16 }, ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSize({ 350, 205 }, ImGuiCond_FirstUseEver);
	if (ImGui::Begin("Planet terrain")) {
		if (m_SelectedCountry != 0) {
			ImGui::TextWrapped("%s", m_Countries[m_SelectedCountry].c_str());
			if (m_SelectedSubdivision != 0) {
				ImGui::TextWrapped("%s", m_Subdivisions[m_SelectedSubdivision].name.c_str());
			} else {
				ImGui::TextWrapped("Click within the country to select a state or province.");
			}
			if (ImGui::Button("Clear selection")) {
				SelectRegion(0, 0);
			}
		} else {
			ImGui::TextWrapped("Click the globe to select a country.");
		}
		ImGui::Separator();
		ImGui::SliderFloat("Elevation scale", &m_HeightScale,
			0.0f, 0.2f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat("Elevation power", &m_HeightPow,
			0.0f, 2.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
		if (ImGui::Button("Reset defaults")) {
			m_HeightScale = 0.02f;
			m_HeightPow = 0.5f;
		}
	}
	ImGui::End();
	ImGui::Render();
}

bool Renderer::DrawFrame(const FrameContext& frame) {
	struct PushConstants {
		glm::mat4 viewProjection;
		uint32_t heightmapIndex;
		uint32_t colorMapIndex;
		uint32_t samplerIndex;

		float heightScale;
		float heightPow;
		uint32_t borderMapIndex;
		uint32_t regionMapIndex;
		uint32_t regionSamplerIndex;
		uint32_t selectedCountry;
		uint32_t selectedSubdivision;
	} parameters{
		m_Camera.ViewProjection(static_cast<float>(frame.width) / static_cast<float>(frame.height)),
		m_Heightmap->GetSampledImageDescriptorIndex(),
		m_ColorMap->GetSampledImageDescriptorIndex(),
		m_MapSampler->GetDescriptorIndex(),
		m_HeightScale,
		m_HeightPow,
		m_BorderMap->GetSampledImageDescriptorIndex(),
		m_RegionMap->GetSampledImageDescriptorIndex(),
		m_RegionSampler->GetDescriptorIndex(),
		m_SelectedCountry,
		m_SelectedSubdivision,
	};

	const auto click = std::exchange(m_PendingClick, std::nullopt);
	RenderGraph graph(m_DebugCallback);
	const auto heightmap = graph.ImportTexture(m_Heightmap.Raw(), TextureLayout::ShaderRead);
	const auto colorMap = graph.ImportTexture(m_ColorMap.Raw(), TextureLayout::ShaderRead);
	const auto borderMap = graph.ImportTexture(m_BorderMap.Raw(), TextureLayout::ShaderRead);
	const auto regionMap = graph.ImportTexture(m_RegionMap.Raw(), TextureLayout::ShaderRead);
	const auto backbuffer = graph.ImportBackBuffer(*m_Swapchain, frame);
	const auto pickTarget = graph.CreateTexture({
		.width = frame.width,
		.height = frame.height,
		.format = TextureFormat::RGBA8_UNorm,
		.usage = TextureUsage::RenderTarget | TextureUsage::TransferSrc,
		.debugName = "Visible region IDs",
	});
	// Match the acquired frame so resizing also resizes the depth target.
	const auto depth = graph.CreateTexture({
		.width = frame.width,
		.height = frame.height,
		.format = TextureFormat::D32_Float,
		.usage = TextureUsage::DepthStencil,
		.debugName = "Sphere depth",
	});
	graph.AddPass({
			.name = "Draw Earth",
			.resources = {
				RenderGraphUse::ColorAttachmentWrite(backbuffer),
				RenderGraphUse::ColorAttachmentWrite(pickTarget),
				RenderGraphUse::SampledRead(heightmap, PipelineStage::VertexShader),
				RenderGraphUse::SampledRead(colorMap),
				RenderGraphUse::SampledRead(borderMap),
				RenderGraphUse::SampledRead(regionMap),
				{depth,
					{PipelineStage::EarlyFragmentTests | PipelineStage::LateFragmentTests,
					 ResourceAccess::DepthStencilRead  | ResourceAccess::DepthStencilWrite},
					 TextureLayout::DepthStencilAttachment, RenderGraphAccess::Write},
			},
		},
		[&](RenderGraphContext& context) {
			auto& commands = context.GetCommands();
			commands.BeginRendering({
				.colorAttachments = {{
					.target = frame.backBufferView,
					.clearColor = {0.025f, 0.035f, 0.06f, 1.0f},
				}, {
					.target = context.GetTexture(pickTarget)->GetTextureView(),
					.loadOp = click ? LoadOp::Clear : LoadOp::DontCare,
					.storeOp = click ? StoreOp::Store : StoreOp::DontCare,
				}},
				.hasDepth = true,
				.depthAttachment = {
					.target = context.GetTexture(depth)->GetTextureView(),
					.depthLoadOp = LoadOp::Clear,
					.depthStoreOp = StoreOp::DontCare,
					.clear = {.depth = 1.0f},
				},
				.renderArea = {.width = frame.width, .height = frame.height},
			});
			commands.SetViewport({
				.width = static_cast<float>(frame.width),
				.height = static_cast<float>(frame.height),
			});
			commands.SetScissor({
				.width = frame.width,
				.height = frame.height
			});
			commands.SetGraphicsState({
				.raster = { .cullMode = CullMode::Back, .frontCounterClockwise = true },
				.depth = { .depthTestEnable = true, .depthWriteEnable = true, .compareOp = CompareOp::Less },
			});

			commands.BindShaderProgram(m_Shader.Raw());
			commands.UseResource(m_Heightmap.Raw());
			commands.UseResource(m_ColorMap.Raw());
			commands.UseResource(m_MapSampler.Raw());
			commands.UseResource(m_BorderMap.Raw());
			commands.UseResource(m_RegionMap.Raw());
			commands.UseResource(m_RegionSampler.Raw());
			commands.SetPushConstants(&parameters, sizeof(parameters));

			commands.BindVertexBuffer(m_VertexBuffer.Raw());
			commands.BindIndexBuffer(m_IndexBuffer.Raw());

			commands.DrawIndexed(static_cast<uint32_t>(m_IndexBuffer->GetSize() / sizeof(uint32_t)));

			commands.EndRendering();
		}
	);

	RenderGraphResource pickReadback;
	constexpr uint32_t regionPixelBytes = 4;
	if (click) {
		pickReadback = graph.CreateBuffer({
			.size = uint64_t(frame.width) * frame.height * regionPixelBytes,
			.usage = BufferUsage::TransferDst,
			.memoryUsage = MemoryUsage::GPUToCPU,
			.debugName = "Region pick readback",
		});
		graph.AddPass({
			.name = "Read region selection",
			.resources = {
				{pickTarget, {PipelineStage::Transfer, ResourceAccess::TransferRead}, TextureLayout::TransferSrc},
				{pickReadback, {PipelineStage::Transfer, ResourceAccess::TransferWrite},
					TextureLayout::Undefined, RenderGraphAccess::Write},
			},
		}, [&](RenderGraphContext& context) {
			context.GetCommands().CopyTextureToBuffer(context.GetTexture(pickTarget),
				context.GetBuffer(pickReadback), {.width = frame.width, .height = frame.height});
		});
	}

	bool uiSucceeded = true;
	graph.AddPass({
		.name = "Planet controls",
		.resources = {RenderGraphUse::ColorAttachmentWrite(backbuffer)},
	}, [&](RenderGraphContext& context) {
		auto& commands = context.GetCommands();
		commands.BeginRendering({
			.colorAttachments = {{.target = frame.backBufferView, .loadOp = LoadOp::Load}},
			.renderArea = {.width = frame.width, .height = frame.height},
		});

		// ImGui expects the color space to be linear for sRGB formats, and sRGB for linear formats.
		const auto format = m_Swapchain->GetBackBufferFormat();
		const auto colorSpace = (format == TextureFormat::RGBA8_SRGB || format == TextureFormat::BGRA8_SRGB)
			? ImGuiColorSpace::Linear : ImGuiColorSpace::SRGB;
		uiSucceeded = m_ImGui.RenderDrawData(commands, *ImGui::GetDrawData(), 1, colorSpace) == Result::Success;

		commands.EndRendering();
	});

	RenderGraphSubmission submission;
	if (graph.Submit(*m_Device, submission, m_TransientResources.get()) != Result::Success) {
		std::cerr << "Planet rendergraph submission failed.\n";
		
		return false;
	}

	if (click) {
		const auto x = std::min(static_cast<uint32_t>(click->x * frame.width), frame.width - 1);
		const auto y = std::min(static_cast<uint32_t>(click->y * frame.height), frame.height - 1);
		const auto offset = (uint64_t(y) * frame.width + x) * regionPixelBytes;
		std::array<uint8_t, regionPixelBytes> ids{};
		submission.Wait(*m_Device);
		if (graph.GetBuffer(pickReadback)->ReadData(ids.data(), ids.size(), offset) != Result::Success) {
			std::cerr << "Failed to read region selection.\n";
			return false;
		}
		SelectRegion(ids[0] | (uint32_t(ids[1]) << 8), ids[2] | (uint32_t(ids[3]) << 8));
	}

	return uiSucceeded;
}

bool Renderer::LoadTexture(const std::filesystem::path& path, TextureFormat format, Ref<Texture>& texture) {
	int width = 0;
	int height = 0;
	int channels = 0;
	int components = STBI_rgb_alpha;
	if (format == TextureFormat::R8_UNorm) {
		components = STBI_grey;
	} else if (format == TextureFormat::RG8_UNorm) {
		components = STBI_grey_alpha;
	}
	const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
		stbi_load(path.string().c_str(), &width, &height, &channels, components), stbi_image_free);
	if (!pixels) {
		std::cerr << "Failed to load planet image: " << path << ": " << stbi_failure_reason() << '\n';
		return false;
	}

	const uint64_t size = uint64_t(width) * uint64_t(height) * components;
	if (size > UINT32_MAX ||
		m_Device->CreateTexture({
			.width = uint32_t(width),
			.height = uint32_t(height),
			.format = format,
			.usage = TextureUsage::ShaderResource | TextureUsage::TransferDst,
		}, texture) != Result::Success ||
		texture->UploadData(pixels.get(), uint32_t(size)) != Result::Success) {
		std::cerr << "Failed to upload planet image: " << path << '\n';
		return false;
	}

	return true;
}

bool Renderer::LoadPoliticalMap(const std::filesystem::path& images) {
	// Natural Earth Admin 0 and Admin 1 data, rasterized in equirectangular coordinates.
	const auto namesPath = images / "political_names.txt";
	std::ifstream names(namesPath);
	uint32_t countryCount = 0;
	uint32_t subdivisionCount = 0;
	std::string line;
	const auto invalidNames = [&] {
		std::cerr << "Failed to load political region names: " << namesPath << '\n';
		return false;
	};
	if (!(names >> countryCount >> subdivisionCount) || countryCount == 0 || countryCount > UINT16_MAX ||
		subdivisionCount > UINT16_MAX) {
		return invalidNames();
	}
	std::getline(names, line);
	// Index zero represents no region in both tables.
	m_Countries.resize(countryCount + 1);
	m_Subdivisions.resize(subdivisionCount + 1);
	for (uint32_t id = 1; id <= countryCount; ++id) {
		if (!std::getline(names, m_Countries[id]) || m_Countries[id].empty()) {
			return invalidNames();
		}
	}
	for (uint32_t id = 1; id <= subdivisionCount; ++id) {
		if (!std::getline(names, line)) {
			return invalidNames();
		}
		const size_t separator = line.find(' ');
		if (separator == std::string::npos || separator + 1 == line.size()) {
			return invalidNames();
		}
		auto& subdivision = m_Subdivisions[id];
		const char* end = line.data() + separator;
		const auto result = std::from_chars(line.data(), end, subdivision.country);
		if (result.ec != std::errc{} || result.ptr != end || subdivision.country > countryCount) {
			return invalidNames();
		}
		subdivision.name = line.substr(separator + 1);
	}

	return LoadTexture(images / "political_borders.png", TextureFormat::RG8_UNorm, m_BorderMap) &&
		LoadTexture(images / "political_ids.png", TextureFormat::RGBA8_UNorm, m_RegionMap) &&
		m_Device->CreateSampler({
			.minFilter = Filter::Nearest,
			.magFilter = Filter::Nearest,
			.addressU = SamplerAddressMode::Repeat,
			.addressV = SamplerAddressMode::ClampToEdge,
		}, m_RegionSampler) == Result::Success;
}

void Renderer::SelectRegion(uint32_t country, uint32_t subdivision) {
	const bool withinSelectedCountry = country != 0 && country == m_SelectedCountry;
	m_SelectedCountry = country < m_Countries.size() ? country : 0;
	m_SelectedSubdivision = withinSelectedCountry && subdivision < m_Subdivisions.size() &&
		m_Subdivisions[subdivision].country == country ? subdivision : 0;
}

Renderer::Mesh Renderer::CreateSpherifiedCube(uint32_t subdivisions) {
	Mesh mesh;
	if (subdivisions < 1) {
		subdivisions = 1;
	}

	// 6 face normals (right, left, top, bottom, front, back)
	const glm::vec3 normals[6] = {
		{ 1.0f,  0.0f,  0.0f },
		{ -1.0f, 0.0f,  0.0f },
		{ 0.0f,  1.0f,  0.0f },
		{ 0.0f, -1.0f,  0.0f },
		{ 0.0f,  0.0f,  1.0f },
		{ 0.0f,  0.0f, -1.0f }
	};

	uint32_t ringStride = static_cast<uint32_t>(subdivisions + 1);
	mesh.vertices.reserve(6ull * ringStride * ringStride);
	mesh.indices.reserve(36ull * subdivisions * subdivisions);

	for (int f = 0; f < 6; ++f) {
		const glm::vec3& n = normals[f];
		// Build orthonormal tangent (u) and bitangent (v) axes on the face
		glm::vec3 up = (std::fabs(n.y) < 0.999f) ? glm::vec3{ 0.0f, 1.0f, 0.0f } : glm::vec3{ 1.0f, 0.0f, 0.0f };
		glm::vec3 u = glm::normalize(glm::vec3{
			up.y * n.z - up.z * n.y,
			up.z * n.x - up.x * n.z,
			up.x * n.y - up.y * n.x
		});
		glm::vec3 v = {
			n.y * u.z - n.z * u.y,
			n.z * u.x - n.x * u.z,
			n.x * u.y - n.y * u.x
		};

		uint32_t baseVertex = static_cast<uint32_t>(mesh.vertices.size());

		for (uint32_t iy = 0; iy <= subdivisions; ++iy) {
			float ty = (2.0f * static_cast<float>(iy)) / static_cast<float>(subdivisions) - 1.0f;
			for (uint32_t ix = 0; ix <= subdivisions; ++ix) {
				float tx = (2.0f * static_cast<float>(ix)) / static_cast<float>(subdivisions) - 1.0f;

				glm::vec3 cubePt{
					n.x + tx * u.x + ty * v.x,
					n.y + tx * u.y + ty * v.y,
					n.z + tx * u.z + ty * v.z
				};
				glm::vec3 sphereDir = glm::normalize(cubePt);
				mesh.vertices.push_back({
					.position = sphereDir,
				});
			}
		}

		for (uint32_t iy = 0; iy < subdivisions; iy++) {
			for (uint32_t ix = 0; ix < subdivisions; ix++) {
				uint32_t i0 = baseVertex + iy * ringStride + ix;
				uint32_t i1 = i0 + 1;
				uint32_t i2 = i0 + ringStride;
				uint32_t i3 = i2 + 1;

				// u cross v points outward, so wind each triangle in that direction.
				mesh.indices.push_back(i0);
				mesh.indices.push_back(i1);
				mesh.indices.push_back(i2);

				mesh.indices.push_back(i1);
				mesh.indices.push_back(i3);
				mesh.indices.push_back(i2);
			}
		}
	}

	return mesh;
}
