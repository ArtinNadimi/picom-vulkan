#version 450

layout(location = 0) in vec2 frag_texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D tex;
layout(set = 0, binding = 1) uniform sampler2D mask_tex;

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

vec2 rectangle_sdf(vec2 point, vec2 half_size) {
	vec2 d = max(abs(point) - half_size, 0.0);
	float l = length(d);
	return vec2(l, l / (max(d.x, d.y) + 1e-8));
}

float compute_mask_factor() {
	if (pc.has_mask == 0) {
		return 1.0;
	}
	vec2 mask_size = vec2(textureSize(mask_tex, 0));
	vec2 maskcoord = frag_texcoord - pc.mask_offset;
	vec4 mask = texture(mask_tex, maskcoord / mask_size);
	if (pc.mask_corner_radius != 0.0) {
		vec2 inner_size = mask_size - vec2(pc.mask_corner_radius) * 2.0;
		vec2 sdf = rectangle_sdf(maskcoord - mask_size / 2.0, inner_size / 2.0);
		float dist = sdf.x - pc.mask_corner_radius + sdf.y / 2.0;
		if (dist > 0.0) {
			mask.r *= (1.0 - clamp(dist, 0.0, sdf.y) / (sdf.y + 1e-8));
		}
	}
	if (pc.mask_inverted != 0) {
		mask.r = 1.0 - mask.r;
	}
	return mask.r;
}

void main() {
	vec2 texsize = vec2(textureSize(tex, 0));
	vec4 c = texture(tex, frag_texcoord / texsize);

	if (pc.invert_color != 0) {
		c = vec4(c.aaa - c.rgb, c.a);
	}

	c = c * pc.tint;

	if (pc.corner_radius != 0.0) {
		vec2 half_size = pc.effective_size / 2.0;
		vec2 inner_half = max(half_size - vec2(pc.corner_radius), vec2(0.0));
		vec2 sdf = rectangle_sdf(frag_texcoord - half_size, inner_half);
		float dist = sdf.x - pc.corner_radius + sdf.y / 2.0;
		if (dist > 0.0) {
			c *= (1.0 - clamp(dist, 0.0, sdf.y) / (sdf.y + 1e-8));
		} else if (pc.border_width > 0.0) {
			float inner_dist = sdf.x - (pc.corner_radius - pc.border_width) + sdf.y / 2.0;
			if (inner_dist > 0.0) {
				vec4 border_color = texture(tex, vec2(0.0, 0.5));
				if (pc.invert_color != 0) {
					border_color = vec4(border_color.aaa - border_color.rgb, border_color.a);
				}
				border_color *= pc.tint;
				float factor = clamp(inner_dist, 0.0, sdf.y) / (sdf.y + 1e-8);
				c = mix(c, border_color, factor);
			}
		}
	}

	c *= compute_mask_factor();

	if (pc.is_mask_target != 0) {
		out_color = vec4(c.a);
	} else {
		out_color = c;
	}
}
