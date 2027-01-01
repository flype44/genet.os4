# SPDX-License-Identifier: MPL-2.0
# genet.device for AmigaOS 4. "make docker" builds it in Marlon Beijer's cross compiler image, "make test" runs the
# hardware part on the PC.
NAME = genet.device
VERSION = 0
REVISION = 1
DATE = 2.1.2027
IMAGE = amigadev/crosstools:ppc-amigaos

CC = ppc-amigaos-gcc
CFLAGS = -std=gnu17 -O2 -mcpu=750 -ffreestanding -fno-common -fno-pic -msdata=none -Wall -Wextra -Werror -Iinclude \
	-DLIBRARY_NAME='"$(NAME)"' -DLIBRARY_VERSION=$(VERSION) -DLIBRARY_REVISION=$(REVISION) \
	-DVERSION_STRING='"$(NAME) $(VERSION).$(REVISION) ($(DATE))\r\n"'
LDFLAGS = -nostdlib -nostartfiles -Wl,-q,-e,doNotExecute

OBJECTS = $(addprefix build/,resident.o open.o unit.o sana.o callbacks.o hardware.o registers.o memory.o genet.o)
HEADERS = $(wildcard include/*.h)

build/$(NAME): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) -lgcc

build/%.o: src/os4/%.c $(HEADERS) Makefile | build
	$(CC) $(CFLAGS) -c -o $@ $<

build/%.o: src/%.c $(HEADERS) Makefile | build
	$(CC) $(CFLAGS) -c -o $@ $<

build:
	mkdir -p build

docker:
	docker run --rm --network none -u "$$(id -u):$$(id -g)" -v "$(CURDIR):/w" -w /w $(IMAGE) make

test: | build
	gcc -std=gnu17 -g -fsanitize=address,undefined -Wall -Wextra -Iinclude -o build/test tests/genet.c src/genet.c
	build/test

.PHONY: docker test
