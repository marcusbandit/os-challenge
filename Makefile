# Tell gcc where to look for .h files
CFLAGS = -O3 -Wall -Wextra -I. -Iheaders

# These are all the .c files we want to compile
SOURCES = $(wildcard code/*.c)

# Turn the .c filenames into .o filenames
OBJECTS = $(SOURCES:.c=.o)

program: $(OBJECTS)
	gcc $(OBJECTS) -o program

clean:
	rm -f $(OBJECTS) program
build: 
	make clean
	make program
run: 
	./program