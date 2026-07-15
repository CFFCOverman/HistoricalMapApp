#include "OrbitCamera.h"

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <algorithm>

namespace HistoricalMap {

	OrbitCamera::OrbitCamera()
	{
		// m_Projection is inherited (protected) from Hazel::Camera.
		m_Projection = glm::perspective(
			glm::radians(m_Fov), m_AspectRatio, m_Near, m_Far);
		Recompute();
	}

	void OrbitCamera::SetViewport(float width, float height)
	{
		if (width <= 0.0f || height <= 0.0f) return;
		m_AspectRatio = width / height;
		m_Projection = glm::perspective(
			glm::radians(m_Fov), m_AspectRatio, m_Near, m_Far);
		Recompute();
	}

	void OrbitCamera::SetYaw(float deg)
	{
		m_Yaw = deg;
		Recompute();
	}
	void OrbitCamera::SetPitch(float deg)
	{
		m_Pitch = glm::clamp(deg, -89.0f, 89.0f);
		Recompute();
	}
	void OrbitCamera::SetDistance(float d)
	{
		m_Distance = glm::clamp(d, m_MinDist, m_MaxDist);
		Recompute();
	}

	void OrbitCamera::OrbitBy(float yawDeltaDeg, float pitchDeltaDeg)
	{
		m_Yaw   += yawDeltaDeg;
		m_Pitch  = glm::clamp(m_Pitch + pitchDeltaDeg, -89.0f, 89.0f);
		// Keep yaw in (-180, 180] for the shortest-path target math.
		while (m_Yaw >  180.0f) m_Yaw -= 360.0f;
		while (m_Yaw < -180.0f) m_Yaw += 360.0f;
		Recompute();
	}

	void OrbitCamera::ZoomBy(float distanceDelta)
	{
		m_Distance = glm::clamp(m_Distance + distanceDelta, m_MinDist, m_MaxDist);
		Recompute();
	}

	void OrbitCamera::OnUpdate(Hazel::Timestep ts)
	{
		if (!m_HasTarget) { Recompute(); return; }

		const float rate = 5.0f;
		const float a    = 1.0f - std::exp(-rate * (float)ts);

		// Shortest-path yaw delta (wrap to [-180, 180]).
		float dy = m_TargetYaw - m_Yaw;
		while (dy >  180.0f) dy -= 360.0f;
		while (dy < -180.0f) dy += 360.0f;
		m_Yaw     += dy * a;
		m_Pitch    = glm::clamp(m_Pitch + (m_TargetPitch    - m_Pitch)    * a, -89.0f, 89.0f);
		m_Distance = glm::clamp(m_Distance + (m_TargetDistance - m_Distance) * a, m_MinDist, m_MaxDist);

		if (std::fabs(dy) < 0.2f &&
		    std::fabs(m_TargetPitch    - m_Pitch)    < 0.2f &&
		    std::fabs(m_TargetDistance - m_Distance) < 0.5f)
		{
			m_Yaw      = m_TargetYaw;
			m_Pitch    = m_TargetPitch;
			m_Distance = m_TargetDistance;
			m_HasTarget = false;
		}
		Recompute();
	}

	void OrbitCamera::Recompute()
	{
		const float yaw   = glm::radians(m_Yaw);
		const float pitch = glm::radians(m_Pitch);

		m_Position = m_Distance * glm::vec3(
			std::cos(pitch) * std::sin(yaw),
			std::sin(pitch),
			std::cos(pitch) * std::cos(yaw)
		);

		const glm::mat4 view = glm::lookAt(
			m_Position,
			glm::vec3(0.0f, 0.0f, 0.0f),
			glm::vec3(0.0f, 1.0f, 0.0f));
		m_Transform      = glm::inverse(view);

		// Dynamic near plane (M163): as the camera descends toward the surface
		// (globe radius = 90) the near plane must shrink or the ground clips -
		// this is what lets the satellite layer zoom to street level. Far view
		// keeps the normal 0.5 near.
		const float alt   = m_Distance - 90.0f;
		const float nearP = glm::clamp(alt * 0.30f, 0.001f, m_Near);
		m_Projection = glm::perspective(glm::radians(m_Fov), m_AspectRatio, nearP, m_Far);
		m_ViewProjection = m_Projection * view;
	}

	bool OrbitCamera::RaySphereHit(float ndcX, float ndcY, float sphereRadius,
	                               glm::vec3& outHit) const
	{
		// Build a world-space ray from camera through (ndcX, ndcY).
		const glm::mat4 invVP = glm::inverse(m_ViewProjection);
		glm::vec4 nearH = invVP * glm::vec4(ndcX, ndcY, -1.0f, 1.0f);
		glm::vec4 farH  = invVP * glm::vec4(ndcX, ndcY,  1.0f, 1.0f);
		const glm::vec3 nearP = glm::vec3(nearH) / nearH.w;
		const glm::vec3 farP  = glm::vec3(farH)  / farH.w;
		const glm::vec3 dir   = glm::normalize(farP - nearP);
		const glm::vec3 O     = m_Position;

		// |O + t*D|^2 = R^2  →  t^2 + 2(O·D)t + (|O|^2 - R^2) = 0  (|D|=1).
		const float b = glm::dot(O, dir);
		const float c = glm::dot(O, O) - sphereRadius * sphereRadius;
		const float disc = b * b - c;
		if (disc < 0.0f) return false;
		const float t = -b - std::sqrt(disc);   // front hit
		if (t < 0.0f) return false;             // sphere behind camera
		outHit = O + t * dir;
		return true;
	}

} // namespace HistoricalMap
