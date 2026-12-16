CXXFLAGS = -std=c++20 -O2 -Wall -Wextra
CFLAGS = -O2
LDFLAGS = -static -s

OBJECTS = main.o project_compiler.o runtime_song.o player.o renderer.o ayumi/ayumi.o

nextdaw2wav: $(OBJECTS)
	$(CXX) $(LDFLAGS) $(OBJECTS) -o $@ -lm

$(OBJECTS): $(wildcard *.h) ayumi/ayumi.h

clean:
	rm -f $(OBJECTS) nextdaw2wav

.PHONY: clean
