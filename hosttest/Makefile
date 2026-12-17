# Host build of the library, mkfs, fsck and the scenarios. The Amiga
# handler is not built here.

CC      = gcc
CFLAGS  = -std=c99 -Wall -O2 -D_XOPEN_SOURCE=500 -D_DEFAULT_SOURCE \
          -D_FILE_OFFSET_BITS=64 -DVERSION=\"1.13\" -DEXFAT_HOSTTEST
LIBINC  = -I../libexfat
MKFSINC = -I../libexfat -I../mkfs

LIBSRC  = cluster.c io.c log.c lookup.c mount.c node.c repair.c time.c \
          utf.c utils.c
LIBOBJ  = $(addprefix build/lib/,$(LIBSRC:.c=.o))

MKFSSRC = cbm.c fat.c main.c mkexfat.c rootdir.c uct.c uctc.c vbr.c
MKFSOBJ = $(addprefix build/mkfs/,$(MKFSSRC:.c=.o))

.PHONY: all test clean

all: build/fstest build/unittest build/mkexfatfs build/exfatfsck

test: all
	./run-tests.sh

build/lib/%.o: ../libexfat/%.c
	@mkdir -p build/lib
	$(CC) $(CFLAGS) $(LIBINC) -c -o $@ $<

build/mkfs/%.o: ../mkfs/%.c
	@mkdir -p build/mkfs
	$(CC) $(CFLAGS) $(MKFSINC) -c -o $@ $<

build/fsck.o: ../fsck/main.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(LIBINC) -c -o $@ $<

build/fstest.o: fstest.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(LIBINC) -c -o $@ $<

build/unittest.o: unittest.c
	@mkdir -p build
	$(CC) $(CFLAGS) -I. -c -o $@ $<

build/amigaos.o: ../amiga/amigaos.c
	@mkdir -p build
	$(CC) $(CFLAGS) -I. -c -o $@ $<

build/fstest: build/fstest.o $(LIBOBJ)
	$(CC) -o $@ build/fstest.o $(LIBOBJ)

build/unittest: build/unittest.o build/amigaos.o
	$(CC) -o $@ build/unittest.o build/amigaos.o

build/mkexfatfs: $(MKFSOBJ) $(LIBOBJ)
	$(CC) -o $@ $(MKFSOBJ) $(LIBOBJ)

build/exfatfsck: build/fsck.o $(LIBOBJ)
	$(CC) -o $@ build/fsck.o $(LIBOBJ)

clean:
	rm -rf build
