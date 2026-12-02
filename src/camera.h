#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

class Camera {
public:
	void Update(float forwardInput, float rightInput, float pitchInput, float deltaSeconds) {
		// Updated controls
		constexpr float zoomSpeed = 1.0f;
		m_ZoomRadius -= pitchInput * zoomSpeed * deltaSeconds;
		m_Yaw += std::remainder(-rightInput * zoomSpeed * deltaSeconds, glm::two_pi<float>());
		m_Pitch = std::clamp(m_Pitch - forwardInput * zoomSpeed * deltaSeconds, -glm::radians(89.0f), glm::radians(89.0f));
		m_Position = -Forward() * m_ZoomRadius;
	}

	glm::mat4 ViewProjection(float aspectRatio) const {
		glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(60.0f), aspectRatio, 0.01f, 1000.0f);
		// Vulkan's positive-height viewport has its Y axis pointing down.
		projection[1][1] *= -1.0f;

		return projection * glm::lookAtRH(m_Position, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	}

private:
	glm::vec3 Forward() const {
		return {std::sin(m_Yaw) * std::cos(m_Pitch), std::sin(m_Pitch),
			-std::cos(m_Yaw) * std::cos(m_Pitch)};
	}

	glm::vec3 m_Position{0.0f, 0.0f, 3.0f};
	float m_ZoomRadius = 3.0f;
	float m_Yaw = 0.0f;
	float m_Pitch = 0.0f;
};
