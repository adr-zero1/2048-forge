CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
SDL_CONFIG ?= sdl2-config

CPPFLAGS += -I$(shell $(SDL_CONFIG) --prefix)/include
LDLIBS += $(shell $(SDL_CONFIG) --libs) -lSDL2_ttf -lSDL2_mixer -lm

2048: main.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $< -o $@ $(LDFLAGS) $(LDLIBS)

run: 2048
	./2048

clean:
	rm -f 2048 2048.exe

.PHONY: run clean
