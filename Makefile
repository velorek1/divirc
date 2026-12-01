CC ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -Wall -Wextra
APP_CFLAGS = $(shell $(PKG_CONFIG) --cflags sdl2 gio-2.0 2>/dev/null)
APP_LIBS = $(shell $(PKG_CONFIG) --libs sdl2 gio-2.0 2>/dev/null)
OBJECTS := $(patsubst src/%.c,.build/%.o,$(wildcard src/*.c))

.PHONY: all check-deps check run clean
all: divirc

check-deps:
	@$(PKG_CONFIG) --atleast-version=2.0.18 sdl2 || { echo 'Install pkg-config and SDL2 development files (2.0.18+).'; exit 1; }
	@$(PKG_CONFIG) --exists gio-2.0 || { echo 'Install the GLib/GIO development files.'; exit 1; }

.build:
	mkdir -p $@

.build/%.o: src/%.c | check-deps .build
	$(CC) $(CPPFLAGS) $(APP_CFLAGS) $(CFLAGS) -std=c11 -MMD -MP -c $< -o $@

divirc: $(OBJECTS)
	$(CC) $(LDFLAGS) $^ $(APP_LIBS) $(LDLIBS) -o $@

check: divirc
	SDL_VIDEODRIVER=dummy ./divirc --smoke-test

run: divirc
	./divirc

clean:
	rm -rf .build divirc

-include $(OBJECTS:.o=.d)
