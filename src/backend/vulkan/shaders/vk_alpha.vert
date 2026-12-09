#version 450

layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_texcoord;

layout(push_constant) uniform AlphaPushConstants {
	vec2 target_size;
	float alpha;
} pc;

void main() {
	vec2 ndc = (in_pos / pc.target_size) * 2.0 - 1.0;
	gl_Position = vec4(ndc, 0.0, 1.0);
}
