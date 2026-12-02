#include "renderer.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <algorithm>
#include <charconv>
#include <iostream>
#include <string_view>


using namespace RealRHI;
void LogMessage(const DebugMessage& message) {
	DefaultDebugCallback(message);
}

class Application {
public:
	bool Initialize() {
		return m_Renderer.Initialize(LogMessage);
	}

	bool Run() {
		Uint64 previousTicks = SDL_GetTicksNS();
		while (true) {
			const Uint64 currentTicks = SDL_GetTicksNS();
			const float deltaSeconds = std::min(static_cast<float>(currentTicks - previousTicks) / 1.0e9f, 0.1f);
			previousTicks = currentTicks;
			SDL_Event event;
			while (SDL_PollEvent(&event)) {
				m_Renderer.ProcessEvent(event);
				if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
					return true;
				}
			}
			
			m_Renderer.Update(deltaSeconds);
			switch (m_Renderer.RenderFrame()) {
				case Renderer::FrameResult::Rendered:
					break;
				case Renderer::FrameResult::Skipped:
					SDL_Delay(16);
					continue;
				case Renderer::FrameResult::Failed:
					return false;
			}
		}

		return true;
	}

private:
	Renderer m_Renderer;
};


int main() {
	Application application;
	bool succeeded = application.Initialize() && application.Run();

	return succeeded;
}
