// Tile (M163) — textured patch for the streamed satellite layer, dimmed on the
// night side so it blends with the lit base globe. Vulkan/SPIR-V-style GLSL.
// Camera UBO at binding 0 (Renderer2D), tile image at sampler 0, sun direction
// at binding 2 (binding 1 is the base globe's — must not collide).

#type vertex
#version 450 core

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec2 a_TexCoord;

layout(std140, binding = 0) uniform Camera
{
	mat4 u_ViewProjection;
};

layout(location = 0) out vec2 v_UV;
layout(location = 1) out vec3 v_WorldPos;

void main()
{
	v_UV       = a_TexCoord;
	v_WorldPos = a_Position;
	gl_Position = u_ViewProjection * vec4(a_Position, 1.0);
}

#type fragment
#version 450 core

layout(location = 0) out vec4 o_Color;
layout(location = 1) out int  o_EntityID;

layout(location = 0) in vec2 v_UV;
layout(location = 1) in vec3 v_WorldPos;

layout(binding = 0) uniform sampler2D u_Tile;

layout(std140, binding = 2) uniform TileData
{
	vec4 u_SunDir;   // xyz = direction toward the sun
};

void main()
{
	vec3 col = texture(u_Tile, v_UV).rgb;

	// Satellite imagery is shown at FULL brightness regardless of the sim's
	// day/night (like a map tool). The day/night dimming was reverted; the
	// sun UBO / v_WorldPos are left declared but unused (harmless).
	o_Color    = vec4(col, 1.0);
	o_EntityID = -1;
}
