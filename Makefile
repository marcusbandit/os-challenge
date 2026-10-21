# Tell gcc where to look for .h files
CFLAGS = -O3 -Wall -Wextra -pthread -I. -Iheaders

# These are all the .c files we want to compile
SOURCES = $(wildcard code/*.c)

# Turn the .c filenames into .o filenames
OBJECTS = $(SOURCES:.c=.o)

server: $(OBJECTS)
	gcc -pthread $(OBJECTS) -o server

clean:
	rm -f $(OBJECTS) server
build: 
	make clean
	make server
run: 
	./server 5003