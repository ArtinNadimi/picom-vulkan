#version 450

layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_texcoord;

layout(location = 0) out vec2 frag_texcoord;

layout(push_constant) uniform PushConstants {
	vec2 target_size;
	vec2 effective_size;
	vec4 tint;
	vec2 mask_offset;
	vec2 inv_tex_size;
	float corner_radius;
	float border_width;
	float mask_corner_radius;
	int invert_color;
	int has_mask;
	int mask_inverted;
	int is_mask_target;
} pc;

void main() {
	vec2 ndc = (in_pos / pc.target_size) * 2.0 - 1.0;
	gl_Position = vec4(ndc, 0.0, 1.0);
	frag_texcoord = in_texcoord;
}
