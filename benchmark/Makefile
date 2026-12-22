sources := benchmark/menu.c $(addprefix src/common/lib/,fb.c bmp.c image.c png.c config.c menu.c font_data.c printf.c)

.PHONY: run
run:
	@set -e; cd ..; bin=$$(mktemp); trap 'rm -f "$$bin"' EXIT; \
	$(CC) -O2 -ffreestanding -Iinclude $(CFLAGS) $(sources) -o "$$bin"; \
	"$$bin"
