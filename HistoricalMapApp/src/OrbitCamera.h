#pragma once

// OrbitCamera — perspective camera that orbits a fixed target (the sphere
// at world origin) at variable yaw/pitch/distance. Drives Renderer2D's
// `BeginScene(const Camera&, const glm::mat4& transform)` overload, so all
// existing DrawLine/DrawQuad calls participate in proper 3D perspective.
//
// All animation (yaw, pitch, distance) is target-driven: external code
// pokes SetTarget*, and OnUpdate eases the current values toward them
// using an exponential curve (rate scaled by dt, framerate-independent).

#include <glm/glm.hpp>

#include <Hazel/Renderer/Camera.h>
#include <Hazel/Core/Timestep.h>

namespace HistoricalMap {

	// Inherit from Hazel::Camera so we can set the protected m_Projection
	// matrix directly (this Hazel build doesn't expose a public setter).
	class OrbitCamera : public Hazel::Camera
	{
	public:
		OrbitCamera();

		void SetViewport(float width, float height);

		// Direct setters (snap, no animation).
		void SetYaw(float deg);
		void SetPitch(float deg);
		void SetDistance(float d);

		float GetYaw() const      { return m_Yaw; }
		float GetPitch() const    { return m_Pitch; }
		float GetDistance() const { return m_Distance; }

		// Relative orbit (used by right-drag).
		void OrbitBy(float yawDeltaDeg, float pitchDeltaDeg);
		void ZoomBy(float distanceDelta);

		// Animation targets — OnUpdate eases toward these.
		void SetTargetYaw(float deg)        { m_TargetYaw      = deg; m_HasTarget = true; }
		void SetTargetPitch(float deg)      { m_TargetPitch    = deg; m_HasTarget = true; }
		void SetTargetDistance(float d)     { m_TargetDistance = d;   m_HasTarget = true; }
		bool HasTarget() const              { return m_HasTarget; }
		void CancelTarget()                 { m_HasTarget = false; }

		void OnUpdate(Hazel::Timestep ts);

		// For Renderer2D::BeginScene(camera, transform).
		const Hazel::Camera& GetCamera() const    { return *this; }
		const glm::mat4&     GetTransform() const { return m_Transform; }
		const glm::mat4&     GetViewProjection() const { return m_ViewProjection; }

		glm::vec3 GetPosition() const { return m_Position; }
		// Forward = from camera toward target (origin).
		glm::vec3 GetForward() const  { return glm::normalize(-m_Position); }

		// Cast a screen-space NDC ray (ndcX, ndcY) into world, then intersect
		// the sphere of radius R centered at origin. Front hit only.
		bool RaySphereHit(float ndcX, float ndcY, float sphereRadius,
		                  glm::vec3& outHit) const;

		// Distance clamps so we never enter the sphere or zoom out to nothing.
		void SetDistanceRange(float minD, float maxD) { m_MinDist = minD; m_MaxDist = maxD; }

	private:
		void Recompute();

		glm::mat4 m_Transform      = glm::mat4(1.0f);
		glm::mat4 m_ViewProjection = glm::mat4(1.0f);
		glm::vec3 m_Position       = glm::vec3(0.0f, 0.0f, 220.0f);

		float m_Yaw       = 0.0f;
		float m_Pitch     = -15.0f;
		float m_Distance  = 220.0f;

		float m_TargetYaw      = 0.0f;
		float m_TargetPitch    = -15.0f;
		float m_TargetDistance = 220.0f;
		bool  m_HasTarget = false;

		float m_Fov         = 50.0f;   // degrees, vertical
		float m_AspectRatio = 16.0f / 9.0f;
		float m_Near        = 0.5f;
		float m_Far         = 4000.0f;

		float m_MinDist     = 110.0f;
		float m_MaxDist     = 800.0f;
	};

} // namespace HistoricalMap
