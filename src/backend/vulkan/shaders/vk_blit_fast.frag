#version 450

layout(location = 0) in vec2 frag_texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D tex;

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
	out_color = texture(tex, frag_texcoord * pc.inv_tex_size) * pc.tint;
}
