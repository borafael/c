AC_INIT([c-monorepo], [1.0])
AM_INIT_AUTOMAKE([foreign -Wall -Werror subdir-objects])
AC_CONFIG_MACRO_DIRS([m4])
AM_PROG_AR               # Required for non-POSIX archivers
LT_INIT                  # Initialize Libtool for libraries
AC_PROG_CC               # Check for C compiler

PKG_CHECK_MODULES([SDL2], [sdl2])

# CHECK unit-test framework. Auto-detected so cross-compile builds
# (e.g. MinGW for Windows) succeed when no MinGW build of CHECK is
# available. Pass --enable-tests to fail configure if CHECK is missing,
# or --disable-tests to skip detection entirely.
AC_ARG_ENABLE([tests],
    AS_HELP_STRING([--enable-tests], [Enable CHECK-based unit tests (default: auto)]),
    [enable_tests=$enableval],
    [enable_tests=auto])

have_check=no
if test "x$enable_tests" != "xno"; then
    PKG_CHECK_MODULES([CHECK], [check >= 0.9.6], [have_check=yes], [have_check=no])
    if test "x$have_check" = "xno" && test "x$enable_tests" = "xyes"; then
        AC_MSG_ERROR([tests requested but CHECK >= 0.9.6 not found])
    fi
fi
AM_CONDITIONAL([BUILD_TESTS], [test "x$have_check" = "xyes"])

# Generate config.h with AC_DEFINE results
AC_CONFIG_HEADERS([config.h])

# Raytrace backends. Each backend has an AM_CONDITIONAL that gates
# whether its source files are compiled into libraytrace, and an
# AC_DEFINE that the factory uses to conditionally include the
# backend's case arm at compile time.
#
# CPU is always available — no configure flag needed. Future backends
# (OpenGL, Vulkan, CUDA) will add --enable-<name> flags gated on
# PKG_CHECK_MODULES results.
AC_DEFINE([RT_HAVE_CPU_BACKEND], [1], [CPU backend is always built])
AM_CONDITIONAL([BUILD_CPU_BACKEND], [true])

# Display OpenGL — apps blit raytracer output via FBOs and so always need
# basic GL at link time (independent of whether the OpenGL compute
# backend is built). On Windows, this is opengl32.dll's GL 1.1 entry
# points; GL >= 1.2 functions are loaded at runtime via gl_compat.
case $host_os in
    mingw*|cygwin*|msys*)
        GL_LIBS="-lopengl32"
        GL_CFLAGS=""
        ;;
    darwin*)
        # macOS ships GL as a framework (headers under <OpenGL/>), not
        # libGL; gl_compat.h picks the right header on __APPLE__.
        GL_LIBS="-framework OpenGL"
        GL_CFLAGS="-DGL_SILENCE_DEPRECATION"
        ;;
    *)
        PKG_CHECK_MODULES([GL], [gl], [], [
            AC_CHECK_LIB([GL], [glViewport],
                [GL_LIBS="-lGL"; GL_CFLAGS=""],
                [AC_MSG_ERROR([OpenGL not found])])
        ])
        ;;
esac
AC_SUBST([GL_LIBS])
AC_SUBST([GL_CFLAGS])

# OpenGL compute backend in libraytrace — requires GL 4.3+. Detection
# is auto by default: present → on, absent → off quietly. Pass
# --enable-opengl to fail configure if compute is unavailable, or
# --disable-opengl to skip the backend.
#
# On Windows opengl32.dll only exports GL 1.1, so the backend's GL 4.3
# entry points are loaded at runtime by libs/raytrace/gl_compat.c; there
# is nothing to link-test, so we only check that the headers declare the
# compute API. At runtime the backend declines (apps fall back to CPU)
# when the driver lacks GL 4.3.
AC_ARG_ENABLE([opengl],
    AS_HELP_STRING([--enable-opengl], [Enable OpenGL compute backend (default: auto)]),
    [enable_opengl=$enableval],
    [enable_opengl=auto])

have_opengl_backend=no
if test "x$enable_opengl" != "xno"; then
    case $host_os in
        mingw*|cygwin*|msys*)
            AC_CHECK_TYPE([PFNGLDISPATCHCOMPUTEPROC],
                [have_opengl_backend=yes],
                [if test "x$enable_opengl" = "xyes"; then
                     AC_MSG_ERROR([OpenGL compute backend requested but GL/glext.h lacks GL 4.3 compute declarations])
                 fi],
                [[#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>]])
            ;;
        darwin*)
            # macOS caps OpenGL at 4.1 — no compute shaders.
            if test "x$enable_opengl" = "xyes"; then
                AC_MSG_ERROR([OpenGL compute backend needs GL 4.3; macOS stops at 4.1])
            fi
            ;;
        darwin*)
            # macOS caps OpenGL at 4.1 — no compute shaders.
            if test "x$enable_opengl" = "xyes"; then
                AC_MSG_ERROR([OpenGL compute backend needs GL 4.3; macOS stops at 4.1])
            fi
            ;;
        *)
            AC_CHECK_LIB([GL], [glCreateShader],
                [have_opengl_backend=yes],
                [if test "x$enable_opengl" = "xyes"; then
                     AC_MSG_ERROR([OpenGL compute backend requested but glCreateShader not found])
                 fi])
            ;;
    esac
fi
if test "x$have_opengl_backend" = "xyes"; then
    AC_DEFINE([RT_HAVE_OPENGL_BACKEND], [1], [OpenGL compute backend is available])
fi
AM_CONDITIONAL([BUILD_OPENGL_BACKEND], [test "x$have_opengl_backend" = "xyes"])

# Vulkan compute backend in libraytrace. Detection is auto by default;
# pass --enable-vulkan to fail configure if the loader is missing, or
# --disable-vulkan to skip the backend entirely.
#
# The stub currently issues an image clear via the transfer queue —
# enough to prove instance/device/queue/command-buffer/readback plumbing.
# Replace with a compute pipeline + SPIR-V module when porting the
# raytracer shader from libs/raytrace/opengl/renderer.c.
AC_ARG_ENABLE([vulkan],
    AS_HELP_STRING([--enable-vulkan], [Enable Vulkan compute backend (default: auto)]),
    [enable_vulkan=$enableval],
    [enable_vulkan=auto])

have_vulkan_backend=no
if test "x$enable_vulkan" != "xno"; then
    PKG_CHECK_MODULES([VULKAN], [vulkan],
        [have_vulkan_backend=yes],
        [if test "x$enable_vulkan" = "xyes"; then
             AC_MSG_ERROR([Vulkan backend requested but vulkan.pc not found])
         fi])
    if test "x$have_vulkan_backend" = "xyes"; then
        AC_CHECK_PROG([GLSLC], [glslc], [glslc], [no])
        if test "x$GLSLC" = "xno"; then
            if test "x$enable_vulkan" = "xyes"; then
                AC_MSG_ERROR([Vulkan backend requires glslc (apt install glslc)])
            fi
            have_vulkan_backend=no
        fi
    fi
fi
if test "x$have_vulkan_backend" = "xyes"; then
    AC_DEFINE([RT_HAVE_VULKAN_BACKEND], [1], [Vulkan compute backend is available])
fi
AM_CONDITIONAL([BUILD_VULKAN_BACKEND], [test "x$have_vulkan_backend" = "xyes"])
AC_SUBST([GLSLC])

# Terminal renderer (libs/term + apps/sshorb) — uses POSIX termios,
# fcntl O_NONBLOCK on stdin, ioctl(TIOCGWINSZ), and SIGWINCH. None of
# those work on MinGW so the term/sshorb subdirs are skipped on Windows.
case $host_os in
    mingw*|cygwin*|msys*) build_term=no ;;
    *)                    build_term=yes ;;
esac
AM_CONDITIONAL([BUILD_TERM], [test "x$build_term" = "xyes"])

# apps/ttycam reads a webcam through Video4Linux2 — Linux-only. Skip it
# wherever the V4L2 header is missing (macOS, BSDs).
build_ttycam=no
if test "x$build_term" = "xyes"; then
    AC_CHECK_HEADER([linux/videodev2.h], [build_ttycam=yes])
fi
AM_CONDITIONAL([BUILD_TTYCAM], [test "x$build_ttycam" = "xyes"])

# libs/net links Winsock on Windows; POSIX hosts need nothing extra.
case $host_os in
    mingw*|cygwin*|msys*) NET_LIBS="-lws2_32" ;;
    *)                    NET_LIBS="" ;;
esac
AC_SUBST([NET_LIBS])

# libs/sysinfo reads GPUs, power and the machine ID through IOKit on
# macOS; Linux and Windows need nothing extra (DXGI is loaded at run time).
case $host_os in
    darwin*) SYSINFO_LIBS="-framework IOKit -framework CoreFoundation" ;;
    *)       SYSINFO_LIBS="" ;;
esac
AC_SUBST([SYSINFO_LIBS])

# Tell Autoconf which Makefiles to generate
AC_CONFIG_FILES([
    Makefile
    libs/math/Makefile
    libs/thread/Makefile
    libs/net/Makefile
    libs/sysinfo/Makefile
    libs/physics/Makefile
    libs/scene/Makefile
    libs/raytrace/Makefile
    libs/postfx/Makefile
    libs/ini/Makefile
    libs/slice/Makefile
    libs/battleforge/Makefile
    apps/nbody/Makefile
    apps/rtdemo/Makefile
    apps/mirrors/Makefile
    apps/orb/Makefile
    apps/mech/Makefile
    apps/barrier/Makefile
    apps/anim/Makefile
    apps/pixelart/Makefile
    apps/comic/Makefile
    apps/bloom/Makefile
    apps/halftone/Makefile
    apps/toon/Makefile
    apps/crt/Makefile
    apps/showcase/Makefile
    apps/lowspec/Makefile
    apps/racer/Makefile
    apps/hover/Makefile
    apps/portals/Makefile
    apps/portal_disc/Makefile
    apps/portal_multi/Makefile
    apps/portal_mesh/Makefile
    apps/portal_sphere/Makefile
    apps/rlyeh/Makefile
    apps/room/Makefile
    apps/grand/Makefile
    apps/marble/Makefile
    apps/dungeon/Makefile
    apps/outpost/Makefile
    apps/kmeans/Makefile
    apps/rtworker/Makefile
    apps/rtbench/Makefile
    apps/ricochet/Makefile
    apps/bestiary/Makefile
    apps/planetoid/Makefile
    apps/soccer/Makefile
])
if test "x$build_term" = "xyes"; then
    AC_CONFIG_FILES([libs/term/Makefile apps/tty3d/Makefile])
fi
if test "x$build_ttycam" = "xyes"; then
    AC_CONFIG_FILES([apps/ttycam/Makefile])
fi
AC_OUTPUT
