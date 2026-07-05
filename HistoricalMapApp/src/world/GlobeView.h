#pragma once

// GlobeView — pure 3D-on-2D math for rendering the world as a rotatable
// sphere using Hazel's Renderer2D::DrawLine.
//
// We keep the orthographic 2D camera as-is. Per render frame we transform
// each (lat, lon) through:
//   1. ToSphere(latlon)       → unrotated 3D point on the globe
//   2. Rotate(p, yaw, pitch)  → camera-relative 3D point
//   3. (x, y) is the screen-space position; z is the depth (positive = front)
//
// For picking we go the other way: a mouse-world (x, y) inside the
// sphere's silhouette projects to a unique front lat/lon.

#include <cmath>
#include <optional>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include "MapProjection.h"

namespace HistoricalMap {
namespace GlobeView {

	// Sphere radius in world units. We pick this so the globe lives in
	// roughly the same view-space the flat 360×180 map used to, and the
	// existing OrthographicCameraController setup still frames it well.
	inline constexpr float kRadius = 90.0f;

	// (lat, lon) in degrees → unrotated point on the sphere.
	// Convention: longitude=0 faces +Z, longitude=90 faces +X (east), north pole = +Y.
	inline glm::vec3 ToSphere(const LatLon& ll)
	{
		const float lat = glm::radians(ll.Latitude);
		const float lon = glm::radians(ll.Longitude);
		return kRadius * glm::vec3(
			std::cos(lat) * std::sin(lon),
			std::sin(lat),
			std::cos(lat) * std::cos(lon)
		);
	}

	// Yaw around Y axis, then pitch around X axis. Degrees in.
	inline glm::vec3 Rotate(const glm::vec3& p, float yawDeg, float pitchDeg)
	{
		const float yaw   = glm::radians(yawDeg);
		const float pitch = glm::radians(pitchDeg);
		const float cy = std::cos(yaw),   sy = std::sin(yaw);
		const float cp = std::cos(pitch), sp = std::sin(pitch);
		const glm::vec3 q( cy * p.x + sy * p.z,  p.y,  -sy * p.x + cy * p.z );
		return { q.x, cp * q.y - sp * q.z, sp * q.y + cp * q.z };
	}

	// Inverse of Rotate (un-pitch then un-yaw).
	inline glm::vec3 Unrotate(const glm::vec3& p, float yawDeg, float pitchDeg)
	{
		const float yaw   = -glm::radians(yawDeg);
		const float pitch = -glm::radians(pitchDeg);
		const float cp = std::cos(pitch), sp = std::sin(pitch);
		const glm::vec3 q( p.x, cp * p.y - sp * p.z, sp * p.y + cp * p.z );
		const float cy = std::cos(yaw), sy = std::sin(yaw);
		return { cy * q.x + sy * q.z, q.y, -sy * q.x + cy * q.z };
	}

	// Slerp between two sphere points (R-scaled, not normalised).
	inline glm::vec3 Slerp(const glm::vec3& a, const glm::vec3& b, float t)
	{
		const float dot = glm::dot(a, b) / (kRadius * kRadius);
		const float clamped = glm::clamp(dot, -1.0f, 1.0f);
		const float omega = std::acos(clamped);
		if (omega < 1e-4f) return a + (b - a) * t;
		const float s = std::sin(omega);
		const float wa = std::sin((1.0f - t) * omega) / s;
		const float wb = std::sin(       t  * omega) / s;
		return wa * a + wb * b;
	}

	// 2D world-space XY of the rotated point. Depth (z) is preserved for cull.
	inline glm::vec2 ProjectXY(const glm::vec3& rotated) { return { rotated.x, rotated.y }; }

	inline bool IsFront(const glm::vec3& rotated) { return rotated.z >= 0.0f; }

	// Inverse picking: a 2D world point → front lat/lon if it lands inside the
	// rotated sphere's silhouette.
	inline std::optional<LatLon> Pick(const glm::vec2& worldXY, float yawDeg, float pitchDeg)
	{
		const float r2 = kRadius * kRadius - worldXY.x * worldXY.x - worldXY.y * worldXY.y;
		if (r2 < 0.0f) return std::nullopt;        // outside the disc → off the globe
		const float z = std::sqrt(r2);              // pick the front intersection
		const glm::vec3 rotated{ worldXY.x, worldXY.y, z };
		const glm::vec3 p = Unrotate(rotated, yawDeg, pitchDeg);
		const float lat = glm::degrees(std::asin(glm::clamp(p.y / kRadius, -1.0f, 1.0f)));
		const float lon = glm::degrees(std::atan2(p.x, p.z));
		return LatLon{ lat, lon };
	}

} // namespace GlobeView
} // namespace HistoricalMap
