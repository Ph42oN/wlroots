glesv2 = dependency('glesv2', required: 'gles2' in renderers)
glext_version_str = cc.get_define(
	'GL_GLEXT_VERSION',
	dependencies: glesv2,
	prefix: '#include <GLES2/gl2ext.h>',
)
if glext_version_str == ''
	glext_version_str = '0'
endif
glext_version = glext_version_str.to_int()
if glext_version < 20240815
	glesv2 = dependency(
		'',
		required: 'gles2' in renderers,
		not_found_message: 'GL headers too old',
	)
endif

if not (glesv2.found() and internal_features['egl'])
	subdir_done()
endif

glslang = find_program('glslang', 'glslangValidator', native: true, required: false, disabler: true)

features += { 'gles2-renderer': true }
wlr_deps += glesv2

wlr_files += files(
	'pass.c',
	'pixel_format.c',
	'renderer.c',
	'texture.c',
)

subdir('shaders')
