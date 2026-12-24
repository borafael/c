# Makefile.am (Root Directory)
ACLOCAL_AMFLAGS = -I m4

# Order matters: build the library first, then the apps!
SUBDIRS = libs/math libs/thread libs/net libs/sysinfo libs/physics libs/scene libs/raytrace libs/postfx libs/ini libs/slice libs/battleforge apps/nbody apps/rtdemo apps/mirrors apps/orb apps/mech apps/barrier apps/anim apps/pixelart apps/comic apps/bloom apps/halftone apps/toon apps/crt apps/showcase apps/lowspec apps/racer apps/hover apps/portals apps/portal_disc apps/portal_multi apps/portal_mesh apps/portal_sphere apps/rlyeh apps/room apps/grand apps/marble apps/dungeon apps/outpost apps/kmeans apps/rtworker apps/rtbench apps/ricochet apps/bestiary apps/planetoid apps/soccer

if BUILD_TERM
SUBDIRS += libs/term apps/tty3d
endif
if BUILD_TTYCAM
SUBDIRS += apps/ttycam
endif
