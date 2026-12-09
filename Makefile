TARGET = RetroPlayer

# The source files can sit next to this Makefile or inside a folder called "src".
# If a file exists in both places, the one next to the Makefile is used.
VPATH = src
INCDIR = . src
OBJS = main.o gfx.o viz.o ui.o cover.o meta.o eq.o

CFLAGS = -O2 -G0 -Wall -std=gnu99
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)

LIBDIR =
LIBS = -lpspmp3 -lpspaudio -lpsppower -lpsputility -lpspdisplay -lpspge -lpspctrl -lm
LDFLAGS =

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Music Player
PSP_EBOOT_ICON = ICON0.PNG

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
