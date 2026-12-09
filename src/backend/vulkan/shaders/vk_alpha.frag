#version 450

layout(location = 0) out vec4 out_color;

layout(push_constant) uniform AlphaPushConstants {
	vec2 target_size;
	float alpha;
} pc;

void main() {
	out_color = vec4(pc.alpha);
}
