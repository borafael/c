bin_PROGRAMS = soccer
soccer_SOURCES = main.c \
                 app.c app.h \
                 ui.c ui.h menu.c menu.h replay.c replay.h \
                 match.c match.h \
                 ai.c \
                 render.c render.h \
                 texgen.c texgen.h \
                 flags.c flags.h flag_images.c flag_images.h \
                 hud.c hud.h \
                 figure.c figure.h anim.c anim.h \
                 kit.c kit.h roster.c roster.h

soccer_CPPFLAGS = -I$(top_srcdir)/libs/math \
                  -I$(top_srcdir)/libs/scene \
                  -I$(top_srcdir)/libs/raytrace \
                  -I$(top_srcdir)/libs/thread \
                  -I$(top_srcdir)/libs/physics \
                  $(SDL2_CFLAGS) $(GL_CFLAGS)

soccer_LDADD = $(top_builddir)/libs/raytrace/libraytrace.la \
               $(top_builddir)/libs/scene/libscene.la \
               $(top_builddir)/libs/physics/libphysics.la \
               $(top_builddir)/libs/thread/libthread.la \
               -lm -lpthread $(SDL2_LIBS) $(GL_LIBS)
EXTRA_DIST = tools/gen_flags.sh
dist_noinst_DATA = rosters/README.txt
