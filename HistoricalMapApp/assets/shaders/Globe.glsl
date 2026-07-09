// Globe (M81) — textured, per-pixel-lit Earth sphere.
//
// IMPORTANT: this is a Vulkan/SPIR-V-style GLSL shader (#version 450 with
// std140 uniform blocks + explicit bindings), matching the engine's own
// Renderer2D shaders. The old inline "#version 330 core" globe shader used
// default-block uniforms (uniform vec3 u_CamPos;) which are ILLEGAL under the
// shaderc→Vulkan pipeline Hazel compiles through — that is what hung shader
// creation. Loading this from a FILE also uses the cached, battle-tested path.
//
// Camera matrix comes from the Renderer2D camera UBO already bound at binding 0
// each frame (BeginScene). Our per-frame sun/eye data rides in a second UBO at
// binding 1. The day texture is bound to sampler slot 0.

#type vertex
#version 450 core

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec3 a_Normal;
layout(location = 2) in vec2 a_TexCoord;

layout(std140, binding = 0) uniform Camera
{
	mat4 u_ViewProjection;
};

struct VertexOutput
{
	vec3 WorldPos;
	vec3 Normal;
	vec2 UV;
};

layout(location = 0) out VertexOutput Output;

void main()
{
	Output.WorldPos = a_Position;
	Output.Normal   = a_Normal;
	Output.UV       = a_TexCoord;
	gl_Position = u_ViewProjection * vec4(a_Position, 1.0);
}

#type fragment
#version 450 core

layout(location = 0) out vec4 o_Color;
layout(location = 1) out int  o_EntityID;

struct VertexOutput
{
	vec3 WorldPos;
	vec3 Normal;
	vec2 UV;
};

layout(location = 0) in VertexOutput Input;

layout(std140, binding = 1) uniform GlobeData
{
	vec4 u_CamPos;   // xyz = camera world position
	vec4 u_SunDir;   // xyz = direction toward the sun (need not be normalized)
	vec4 u_Params;   // x = hasNight, y = hasClouds, z = cloudScroll, w = unused
};

layout(binding = 0) uniform sampler2D u_EarthDay;
layout(binding = 1) uniform sampler2D u_EarthNight;   // city lights (optional)
layout(binding = 2) uniform sampler2D u_Clouds;       // grayscale clouds (optional)

void main()
{
	vec3 N = normalize(Input.Normal);
	vec3 V = normalize(u_CamPos.xyz - Input.WorldPos);
	vec3 L = normalize(u_SunDir.xyz);
	vec2 uv = Input.UV;

	float ndl  = dot(N, L);            // signed: >0 day, <0 night
	float diff = max(ndl, 0.0);
	// Smooth day/night blend across the terminator (0 = night, 1 = full day).
	float dayF = smoothstep(-0.12, 0.20, ndl);

	// --- Day ground -------------------------------------------------------
	vec3 base = texture(u_EarthDay, uv).rgb;
	// Unsharp-mask + contrast so the texture reads crisp (esp. at 2K).
	vec2 ts = 1.0 / vec2(textureSize(u_EarthDay, 0));
	vec3 blur = (texture(u_EarthDay, uv + vec2( ts.x, 0.0)).rgb
	           + texture(u_EarthDay, uv + vec2(-ts.x, 0.0)).rgb
	           + texture(u_EarthDay, uv + vec2(0.0,  ts.y)).rgb
	           + texture(u_EarthDay, uv + vec2(0.0, -ts.y)).rgb) * 0.25;
	base = clamp(base + (base - blur) * 0.6, 0.0, 1.0);
	base = clamp((base - 0.5) * 1.08 + 0.5, 0.0, 1.0);

	vec3 ground = base * (0.03 + 0.97 * diff);
	// Warm sunrise/sunset band right at the terminator.
	float warm = exp(-pow((diff - 0.06) / 0.10, 2.0));
	ground += vec3(0.40, 0.18, 0.06) * warm * 0.35;

	// --- Night side: faint continents + city lights -----------------------
	vec3 nightSide = base * 0.015;                       // barely-lit land
	if (u_Params.x > 0.5)
	{
		vec3 lights = texture(u_EarthNight, uv).rgb;     // emissive city glow
		// Warm the lights slightly and boost so they read on the dark side.
		nightSide += lights * vec3(1.15, 1.02, 0.75) * 1.6;
	}

	vec3 surface = mix(nightSide, ground, dayF);

	// --- Clouds -----------------------------------------------------------
	if (u_Params.y > 0.5)
	{
		float cl = texture(u_Clouds, uv + vec2(u_Params.z, 0.0)).r;
		// Clouds are lit by the sun; on the night side they go dark (with a
		// hair of moonlight), so they don't glow over unlit ocean.
		vec3 cloudCol = vec3(1.0) * (0.02 + 0.98 * diff);
		float cloudA = clamp(cl, 0.0, 1.0) * (0.10 + 0.90 * dayF);
		surface = mix(surface, cloudCol, cloudA * 0.9);
	}

	// --- Ocean specular sun-glint (day only, suppressed under cloud) -------
	float ocean = clamp((base.b - base.r) * 3.0, 0.0, 1.0)
	            * (1.0 - dot(base, vec3(0.333)));
	vec3  H = normalize(L + V);
	float spec = pow(max(dot(N, H), 0.0), 64.0) * ocean * diff;
	vec3  col = surface + vec3(1.0, 0.97, 0.85) * spec * 0.9;

	// --- Atmosphere -------------------------------------------------------
	// Rim (Fresnel) blue limb glow, brighter on the lit side.
	float fres = pow(1.0 - max(dot(N, V), 0.0), 3.0);
	col += vec3(0.30, 0.52, 1.0) * fres * (0.22 + 0.78 * diff);
	// Forward-scattered warm haze where the limb meets the terminator
	// (the orange sliver you see from orbit at sunrise/sunset).
	float horizonWarm = fres * exp(-pow((ndl - 0.02) / 0.14, 2.0));
	col += vec3(1.0, 0.45, 0.16) * horizonWarm * 0.55;
	// Gentle overall aerial haze as the surface grazes the view.
	float haze = pow(1.0 - max(dot(N, V), 0.0), 1.6);
	col = mix(col, col + vec3(0.10, 0.16, 0.28), haze * 0.10 * diff);

	o_Color    = vec4(col, 1.0);
	o_EntityID = -1;
}
