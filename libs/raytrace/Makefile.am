noinst_LTLIBRARIES = libraytrace.la

libraytrace_la_SOURCES = renderer.c scene_accel.c gl_compat.c multi/renderer.c \
                         remote/wire.c remote/session.c remote/client.c

if BUILD_CPU_BACKEND
libraytrace_la_SOURCES += cpu/renderer.c cpu/render_chunk.c \
                          cpu/sphere.c cpu/plane.c cpu/disc.c \
                          cpu/cylinder.c cpu/cone.c cpu/torus.c \
                          cpu/triangle.c cpu/box.c \
                          cpu/sprite.c cpu/heightfield.c \
                          cpu/mesh.c cpu/bvh.c cpu/scene_bvh.c
endif

noinst_HEADERS = viewport.h renderer.h scene_accel.h gl_compat.h \
                 sphere.h plane.h disc.h cylinder.h cone.h torus.h \
                 triangle.h box.h geodesic.h \
                 sprite.h heightfield.h mesh.h \
                 cpu/render_chunk.h cpu/bvh.h cpu/scene_bvh.h \
                 remote/wire.h remote/session.h
libraytrace_la_CPPFLAGS = -I$(top_srcdir)/libs/math \
                          -I$(top_srcdir)/libs/scene \
                          -I$(top_srcdir)/libs/thread \
                          -I$(top_srcdir)/libs/raytrace \
                          -I$(top_srcdir)/libs/net \
                          $(GL_CFLAGS)
libraytrace_la_LIBADD = $(top_builddir)/libs/scene/libscene.la \
                        $(top_builddir)/libs/net/libnet.la $(NET_LIBS) -lm -lpthread

if BUILD_OPENGL_BACKEND
libraytrace_la_SOURCES += opengl/renderer.c
libraytrace_la_CPPFLAGS += $(GL_CFLAGS)
libraytrace_la_LIBADD += $(GL_LIBS)
endif

if BUILD_CPU_BACKEND
# Headless split-frame runs, for remote workers (see docker/remote-test.sh).
noinst_PROGRAMS = tools/rtsplit
tools_rtsplit_SOURCES = tools/rtsplit.c tools/bench_scene.h
tools_rtsplit_CFLAGS  = -I$(srcdir) -I$(top_srcdir)/libs/math \
                        -I$(top_srcdir)/libs/scene -I$(top_srcdir)/libs/net
tools_rtsplit_LDADD   = libraytrace.la $(top_builddir)/libs/scene/libscene.la \
                        $(top_builddir)/libs/thread/libthread.la \
                        $(top_builddir)/libs/net/libnet.la \
                        $(GL_LIBS) $(NET_LIBS) -lm -lpthread
endif

if BUILD_TESTS
check_PROGRAMS = tests/check_geodesic
tests_check_geodesic_SOURCES = tests/check_geodesic.c
tests_check_geodesic_CFLAGS  = $(CHECK_CFLAGS) \
                               -I$(srcdir) \
                               -I$(top_srcdir)/libs/math \
                               -I$(top_srcdir)/libs/scene
tests_check_geodesic_LDADD   = $(top_builddir)/libs/scene/libscene.la \
                               $(CHECK_LIBS) -lm
TESTS = tests/check_geodesic

if BUILD_CPU_BACKEND
check_PROGRAMS += tests/check_scene_bvh
tests_check_scene_bvh_SOURCES = tests/check_scene_bvh.c
tests_check_scene_bvh_CFLAGS  = $(CHECK_CFLAGS) \
                                -I$(srcdir) \
                                -I$(top_srcdir)/libs/math \
                                -I$(top_srcdir)/libs/scene
tests_check_scene_bvh_LDADD   = libraytrace.la \
                                $(top_builddir)/libs/scene/libscene.la \
                                $(top_builddir)/libs/thread/libthread.la \
                                $(CHECK_LIBS) $(GL_LIBS) -lm -lpthread
TESTS += tests/check_scene_bvh

check_PROGRAMS += tests/check_multi
tests_check_multi_SOURCES = tests/check_multi.c tests/test_scenes.h
EXTRA_DIST = tests/gl_multi_check.c tools/headless_gl.h
tests_check_multi_CFLAGS  = $(CHECK_CFLAGS) \
                            -I$(srcdir) \
                            -I$(top_srcdir)/libs/math \
                            -I$(top_srcdir)/libs/scene
tests_check_multi_LDADD   = libraytrace.la \
                            $(top_builddir)/libs/scene/libscene.la \
                            $(top_builddir)/libs/thread/libthread.la \
                            $(CHECK_LIBS) $(GL_LIBS) -lm -lpthread
TESTS += tests/check_multi

check_PROGRAMS += tests/check_remote
tests_check_remote_SOURCES = tests/check_remote.c tests/test_scenes.h
tests_check_remote_CFLAGS  = $(CHECK_CFLAGS) \
                             -I$(srcdir) \
                             -I$(top_srcdir)/libs/math \
                             -I$(top_srcdir)/libs/scene \
                             -I$(top_srcdir)/libs/net
tests_check_remote_LDADD   = libraytrace.la \
                             $(top_builddir)/libs/scene/libscene.la \
                             $(top_builddir)/libs/thread/libthread.la \
                             $(top_builddir)/libs/net/libnet.la \
                             $(CHECK_LIBS) $(GL_LIBS) $(NET_LIBS) -lm -lpthread
TESTS += tests/check_remote

check_PROGRAMS += tests/check_shadows
tests_check_shadows_SOURCES = tests/check_shadows.c
tests_check_shadows_CFLAGS  = $(tests_check_scene_bvh_CFLAGS)
tests_check_shadows_LDADD   = $(tests_check_scene_bvh_LDADD)
TESTS += tests/check_shadows

check_PROGRAMS += tests/check_ripples
tests_check_ripples_SOURCES = tests/check_ripples.c
tests_check_ripples_CFLAGS  = $(tests_check_scene_bvh_CFLAGS)
tests_check_ripples_LDADD   = $(tests_check_scene_bvh_LDADD)
TESTS += tests/check_ripples
endif
endif

if BUILD_VULKAN_BACKEND
libraytrace_la_SOURCES += vulkan/renderer.c
libraytrace_la_CPPFLAGS += $(VULKAN_CFLAGS) -I$(builddir)/vulkan
libraytrace_la_LIBADD += $(VULKAN_LIBS)
BUILT_SOURCES = vulkan/raytrace_spv.h
CLEANFILES = vulkan/raytrace.spv vulkan/raytrace_spv.h

vulkan/raytrace.spv: $(srcdir)/vulkan/raytrace.comp
	@$(MKDIR_P) vulkan
	$(GLSLC) --target-env=vulkan1.1 -fshader-stage=compute -O -o $@ $<

vulkan/raytrace_spv.h: vulkan/raytrace.spv
	xxd -i -name raytrace_spv $< > $@
endif
