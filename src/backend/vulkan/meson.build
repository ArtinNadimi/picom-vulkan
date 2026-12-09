glsl_compiler = find_program('glslc', 'glslangValidator', required: true)
py3 = find_program('python3', required: true)

vk_shaders_spv_h = custom_target(
  'vk_shaders_spv_h',
  input: [
    'shaders/vk_blit.vert',
    'shaders/vk_blit.frag',
    'shaders/vk_blit_fast.frag',
    'shaders/vk_alpha.vert',
    'shaders/vk_alpha.frag',
  ],
  output: 'vk_shaders_spv.h',
  command: [
    py3,
    meson.current_source_dir() / 'spv2c.py',
    glsl_compiler.full_path(),
    '@OUTPUT@',
    meson.current_build_dir() / 'spv_tmp',
    '@INPUT@',
  ],
)

srcs += [
  files('vk_core.c', 'vk_image.c', 'vk_render.c'),
  vk_shaders_spv_h,
]
