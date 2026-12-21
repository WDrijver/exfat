/*
	fstest.c

	Drives libexfat against a file-backed disk image, using the same call
	sequences the AmigaOS handler uses.  Each scenario runs on a fresh image
	and is followed by exfatfsck (see run-tests.sh), so allocation, FAT chain
	and directory entry set bugs surface on the build host rather than on a
	card.

	NOTE: the host is little-endian.  This exercises the format LOGIC only -
	it does not test the byte swapping, the Exec device layer, de_MaxTransfer
	chunking or the unaligned read-modify-write in ../amiga/dev_io.c.  Those
	still need hardware.

	Copyright (C) 2026  Willem Drijver

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 2 of the License, or
	(at your option) any later version.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#include "exfat.h"

/* Defined by the host device layer. A data write is any write that is not
   the boot sector. The log records device offsets in call order.
   A cut stops at a data write: exit mode dies before the write lands,
   and failure mode rejects that write and every data write after it. */
extern int exfat_fail_data_pwrite;
extern exfat_off_t exfat_pwrite_log[64];
extern int exfat_pwrite_log_n;
extern void exfat_pwrite_log_reset(void);
extern int exfat_pwrite_cut_at;
extern int exfat_pwrite_cut_exit;
extern int exfat_data_pwrite_count;
extern void exfat_pwrite_cut_reset(void);
extern int exfat_errors;

static const char* image_path;
static int did_unmount;

static struct exfat ef;
static int failures;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) { \
			printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); \
			failures++; \
		} \
	} while (0)

/* ------------------------------------------------------------------ */
/* helpers mirroring the handler's packet sequences                   */
/* ------------------------------------------------------------------ */

/* ACTION_FINDOUTPUT: create then look up (fuse_exfat_create does the same) */
static struct exfat_node* create_file(const char* path)
{
	struct exfat_node* node = NULL;
	int rc = exfat_mknod(&ef, path);

	if (rc != 0)
	{
		printf("  mknod %s failed: %d\n", path, rc);
		return NULL;
	}
	rc = exfat_lookup(&ef, &node, path);
	if (rc != 0)
	{
		printf("  lookup %s failed: %d\n", path, rc);
		return NULL;
	}
	return node;
}

/* ACTION_WRITE */
static int write_at(struct exfat_node* node, const void* buf, size_t size,
		uint64_t offset)
{
	ssize_t n = exfat_generic_pwrite(&ef, node, buf, size, (exfat_off_t)offset);

	return (n == (ssize_t)size) ? 0 : -1;
}

/* ACTION_END */
static void close_file(struct exfat_node* node)
{
	exfat_flush_node(&ef, node);
	exfat_put_node(&ef, node);
}

/* ACTION_DELETE_OBJECT (fuse_exfat_unlink) */
static int delete_file(const char* path)
{
	struct exfat_node* node;
	int rc = exfat_lookup(&ef, &node, path);

	if (rc != 0)
		return rc;
	rc = exfat_unlink(&ef, node);
	exfat_put_node(&ef, node);
	if (rc != 0)
		return rc;
	return exfat_cleanup_node(&ef, node);
}

/* Read a file back and compare against a pattern. */
static int verify(const char* path, const unsigned char* want, size_t size,
		uint64_t offset)
{
	struct exfat_node* node;
	unsigned char* got;
	ssize_t n;
	int rc = exfat_lookup(&ef, &node, path);

	if (rc != 0)
	{
		printf("  lookup %s failed: %d\n", path, rc);
		return -1;
	}
	got = malloc(size);
	if (got == NULL)
	{
		exfat_put_node(&ef, node);
		return -1;
	}
	memset(got, 0, size);
	n = exfat_generic_pread(&ef, node, got, size, (exfat_off_t)offset);
	rc = 0;
	if (n != (ssize_t)size)
	{
		printf("  short read of %s: %ld of %lu\n", path, (long)n,
				(unsigned long)size);
		rc = -1;
	}
	else if (memcmp(got, want, size) != 0)
	{
		size_t i;

		for (i = 0; i < size; i++)
			if (got[i] != want[i])
				break;
		printf("  %s differs at offset %lu: got %02x want %02x\n", path,
				(unsigned long)i, got[i], want[i]);
		rc = -1;
	}
	free(got);
	exfat_put_node(&ef, node);
	return rc;
}

static void fill_pattern(unsigned char* buf, size_t size, unsigned seed)
{
	size_t i;

	for (i = 0; i < size; i++)
		buf[i] = (unsigned char)((i * 31 + seed) & 0xFF);
}

static uint64_t file_size(const char* path)
{
	struct exfat_node* node;
	uint64_t size;

	if (exfat_lookup(&ef, &node, path) != 0)
		return (uint64_t)-1;
	size = node->size;
	exfat_put_node(&ef, node);
	return size;
}

/* ------------------------------------------------------------------ */
/* scenarios                                                          */
/* ------------------------------------------------------------------ */

/* One write smaller than a cluster. */
static void sc_small(void)
{
	unsigned char buf[1000];
	struct exfat_node* node;

	fill_pattern(buf, sizeof(buf), 1);
	node = create_file("/small.bin");
	CHECK(node != NULL, "create /small.bin");
	if (node == NULL)
		return;
	CHECK(write_at(node, buf, sizeof(buf), 0) == 0, "write 1000 bytes");
	close_file(node);
	CHECK(file_size("/small.bin") == sizeof(buf), "size is 1000");
	CHECK(verify("/small.bin", buf, sizeof(buf), 0) == 0, "contents match");
}

/* A write that crosses cluster boundaries. */
static void sc_spanning(void)
{
	size_t size = CLUSTER_SIZE(*ef.sb) * 3 + 1234;
	unsigned char* buf = malloc(size);
	struct exfat_node* node;

	CHECK(buf != NULL, "allocate %lu bytes", (unsigned long)size);
	if (buf == NULL)
		return;
	fill_pattern(buf, size, 2);
	node = create_file("/span.bin");
	CHECK(node != NULL, "create /span.bin");
	if (node != NULL)
	{
		CHECK(write_at(node, buf, size, 0) == 0, "write %lu bytes",
				(unsigned long)size);
		close_file(node);
		CHECK(file_size("/span.bin") == size, "size matches");
		CHECK(verify("/span.bin", buf, size, 0) == 0, "contents match");
	}
	free(buf);
}

/* Write, then extend by writing past the end - exercises ValidDataLength. */
static void sc_grow(void)
{
	unsigned char a[512], b[512], zero[512];
	struct exfat_node* node;
	uint64_t gap = CLUSTER_SIZE(*ef.sb) * 2;

	fill_pattern(a, sizeof(a), 3);
	fill_pattern(b, sizeof(b), 4);
	memset(zero, 0, sizeof(zero));

	node = create_file("/grow.bin");
	CHECK(node != NULL, "create /grow.bin");
	if (node == NULL)
		return;
	CHECK(write_at(node, a, sizeof(a), 0) == 0, "write at 0");
	/* leave a hole, then write past it */
	CHECK(write_at(node, b, sizeof(b), gap) == 0, "write past a hole");
	close_file(node);

	CHECK(file_size("/grow.bin") == gap + sizeof(b), "size spans the hole");
	CHECK(verify("/grow.bin", a, sizeof(a), 0) == 0, "first block intact");
	CHECK(verify("/grow.bin", b, sizeof(b), gap) == 0, "second block intact");
	/* The hole must read as zeroes, never as stale media content - this is
	   the ValidDataLength rule from spec section 7.6.5. */
	CHECK(verify("/grow.bin", zero, sizeof(zero), sizeof(a)) == 0,
			"hole reads as zeroes, not stale data");
}

/* Truncate down, then check the file really shrank. */
static void sc_shrink(void)
{
	size_t size = CLUSTER_SIZE(*ef.sb) * 4;
	unsigned char* buf = malloc(size);
	struct exfat_node* node;

	if (buf == NULL)
		return;
	fill_pattern(buf, size, 5);
	node = create_file("/shrink.bin");
	CHECK(node != NULL, "create /shrink.bin");
	if (node != NULL)
	{
		CHECK(write_at(node, buf, size, 0) == 0, "write %lu bytes",
				(unsigned long)size);
		CHECK(exfat_truncate(&ef, node, 100, true) == 0, "truncate to 100");
		close_file(node);
		CHECK(file_size("/shrink.bin") == 100, "size is 100");
		CHECK(verify("/shrink.bin", buf, 100, 0) == 0, "head preserved");
	}
	free(buf);
}

/* Directories: create, populate, nest. */
static void sc_dirs(void)
{
	unsigned char buf[300];
	struct exfat_node* node;

	fill_pattern(buf, sizeof(buf), 6);
	CHECK(exfat_mkdir(&ef, "/dir") == 0, "mkdir /dir");
	CHECK(exfat_mkdir(&ef, "/dir/sub") == 0, "mkdir /dir/sub");
	node = create_file("/dir/sub/file.bin");
	CHECK(node != NULL, "create nested file");
	if (node != NULL)
	{
		CHECK(write_at(node, buf, sizeof(buf), 0) == 0, "write nested file");
		close_file(node);
		CHECK(verify("/dir/sub/file.bin", buf, sizeof(buf), 0) == 0,
				"nested contents match");
	}
	/* a directory that still has children must not be removable */
	{
		struct exfat_node* d;

		CHECK(exfat_lookup(&ef, &d, "/dir/sub") == 0, "lookup /dir/sub");
		CHECK(exfat_rmdir(&ef, d) != 0, "rmdir refuses a non-empty directory");
		exfat_put_node(&ef, d);
	}
}

/* Rename within a directory and across directories. */
static void sc_rename(void)
{
	unsigned char buf[777];
	struct exfat_node* node;

	fill_pattern(buf, sizeof(buf), 7);
	CHECK(exfat_mkdir(&ef, "/from") == 0, "mkdir /from");
	CHECK(exfat_mkdir(&ef, "/to") == 0, "mkdir /to");
	node = create_file("/from/a.bin");
	CHECK(node != NULL, "create /from/a.bin");
	if (node == NULL)
		return;
	CHECK(write_at(node, buf, sizeof(buf), 0) == 0, "write");
	close_file(node);

	CHECK(exfat_rename(&ef, "/from/a.bin", "/from/b.bin") == 0,
			"rename within a directory");
	CHECK(verify("/from/b.bin", buf, sizeof(buf), 0) == 0,
			"contents survive rename");
	CHECK(exfat_rename(&ef, "/from/b.bin", "/to/c.bin") == 0,
			"move to another directory");
	CHECK(verify("/to/c.bin", buf, sizeof(buf), 0) == 0,
			"contents survive the move");
	CHECK(file_size("/from/b.bin") == (uint64_t)-1, "old name is gone");
}

/* Delete files and directories. */
static void sc_delete(void)
{
	unsigned char buf[64];
	struct exfat_node* node;
	struct exfat_node* d;

	fill_pattern(buf, sizeof(buf), 8);
	CHECK(exfat_mkdir(&ef, "/gone") == 0, "mkdir /gone");
	node = create_file("/gone/f.bin");
	CHECK(node != NULL, "create /gone/f.bin");
	if (node != NULL)
	{
		CHECK(write_at(node, buf, sizeof(buf), 0) == 0, "write");
		close_file(node);
	}
	CHECK(delete_file("/gone/f.bin") == 0, "delete the file");
	CHECK(file_size("/gone/f.bin") == (uint64_t)-1, "file is gone");
	CHECK(exfat_lookup(&ef, &d, "/gone") == 0, "lookup /gone");
	CHECK(exfat_rmdir(&ef, d) == 0, "rmdir the now-empty directory");
	exfat_put_node(&ef, d);
	CHECK(exfat_cleanup_node(&ef, d) == 0, "cleanup");
}

/* Names: long, and outside ASCII. */
static void sc_names(void)
{
	static const char* names[] = {
		"/0123456789012345678901234567890123456789012345678901234567890123456789.bin",
		"/caf\xC3\xA9-\xC3\xBC\xC3\xB1\xC3\xAF.bin",	/* Latin-1 range */
		"/a b c with spaces.bin",
		"/UPPERlower.MiXeD",
	};
	unsigned char buf[128];
	unsigned i;

	fill_pattern(buf, sizeof(buf), 9);
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
	{
		struct exfat_node* node = create_file(names[i]);

		CHECK(node != NULL, "create %s", names[i]);
		if (node == NULL)
			continue;
		CHECK(write_at(node, buf, sizeof(buf), 0) == 0, "write %s", names[i]);
		close_file(node);
		CHECK(verify(names[i], buf, sizeof(buf), 0) == 0, "read %s", names[i]);
	}
}

/* Fragmentation: punch a hole in the allocation, then grow into it. */
static void sc_fragment(void)
{
	size_t chunk = CLUSTER_SIZE(*ef.sb) * 2;
	unsigned char* buf = malloc(chunk);
	struct exfat_node* node;

	if (buf == NULL)
		return;
	fill_pattern(buf, chunk, 10);

	node = create_file("/a.bin");
	if (node != NULL) { write_at(node, buf, chunk, 0); close_file(node); }
	node = create_file("/b.bin");
	if (node != NULL) { write_at(node, buf, chunk, 0); close_file(node); }
	node = create_file("/c.bin");
	if (node != NULL) { write_at(node, buf, chunk, 0); close_file(node); }

	CHECK(delete_file("/b.bin") == 0, "delete the middle file");

	/* /a.bin now has to grow into the freed, non-contiguous space */
	CHECK(exfat_lookup(&ef, &node, "/a.bin") == 0, "lookup /a.bin");
	if (node != NULL)
	{
		CHECK(write_at(node, buf, chunk, chunk) == 0, "grow into the hole");
		close_file(node);
		CHECK(file_size("/a.bin") == chunk * 2, "size doubled");
		CHECK(verify("/a.bin", buf, chunk, 0) == 0, "first half intact");
		CHECK(verify("/a.bin", buf, chunk, chunk) == 0, "second half intact");
	}
	free(buf);
}

/* Keep writing until the volume is full; it must fail cleanly, not corrupt. */
static void sc_fill(void)
{
	size_t chunk = CLUSTER_SIZE(*ef.sb);
	unsigned char* buf = malloc(chunk);
	int i;
	int hit_enospc = 0;

	if (buf == NULL)
		return;
	fill_pattern(buf, chunk, 11);

	for (i = 0; i < 100000 && !hit_enospc; i++)
	{
		char path[64];
		struct exfat_node* node;

		sprintf(path, "/fill%05d.bin", i);
		if (exfat_mknod(&ef, path) != 0)
		{
			hit_enospc = 1;
			break;
		}
		if (exfat_lookup(&ef, &node, path) != 0)
			break;
		if (write_at(node, buf, chunk, 0) != 0)
			hit_enospc = 1;
		close_file(node);
	}
	CHECK(hit_enospc, "running out of space is reported, not ignored");
	printf("  (filled with %d files of %lu bytes)\n", i, (unsigned long)chunk);
	free(buf);
}

/* The free-cluster count is byte-wise since 1.11; this checks it against
   the original bit-by-bit loop on the live bitmap, then again with the
   trailing partial byte deliberately dirtied - bits past cmap.size must
   not count - and after allocating a few clusters. */
static uint32_t count_free_reference(void)
{
	uint32_t n = 0, i;

	for (i = 0; i < ef.cmap.size; i++)
		if (BMAP_GET(ef.cmap.chunk, i) == 0)
			n++;
	return n;
}

static void sc_freecount(void)
{
	uint32_t before, after;
	size_t chunk = CLUSTER_SIZE(*ef.sb);
	unsigned char* buf = malloc(chunk * 3);
	struct exfat_node* node;
	unsigned char* bytes = (unsigned char*) ef.cmap.chunk;
	uint32_t tail = ef.cmap.size % 8;

	CHECK(exfat_count_free_clusters(&ef) == count_free_reference(),
			"byte-wise count matches the bit loop (%u vs %u)",
			exfat_count_free_clusters(&ef), count_free_reference());

	if (tail != 0)
	{
		/* set the bits beyond the last cluster; neither count may move */
		unsigned char saved = bytes[ef.cmap.size / 8];
		bytes[ef.cmap.size / 8] |= (unsigned char) (0xff << tail);
		CHECK(exfat_count_free_clusters(&ef) == count_free_reference(),
				"bits past cmap.size are ignored");
		bytes[ef.cmap.size / 8] = saved;
	}
	else
		printf("  (cluster count is a multiple of 8, no partial byte)\n");

	if (buf == NULL)
		return;
	fill_pattern(buf, chunk * 3, 5);
	before = exfat_count_free_clusters(&ef);
	CHECK(exfat_mknod(&ef, "/freecount.bin") == 0, "create");
	CHECK(exfat_lookup(&ef, &node, "/freecount.bin") == 0, "lookup");
	CHECK(write_at(node, buf, chunk * 3, 0) == 0, "write three clusters");
	close_file(node);
	after = exfat_count_free_clusters(&ef);
	CHECK(before - after == 3, "three clusters fewer free (%u -> %u)",
			before, after);
	CHECK(after == count_free_reference(), "still matches the bit loop");
	free(buf);
}

/* A fragmented file is flushed at its full size, then shrunk. The directory
   entry on the medium must already record the new size before anything else
   is flushed: the FAT chain is cut inside truncate. */
static void sc_shrinkorder(void)
{
	size_t chunk = CLUSTER_SIZE(*ef.sb);
	unsigned char* buf = malloc(chunk);
	struct exfat_node* a;
	struct exfat_node* b;
	struct exfat_entry_meta2 meta;
	le32_t next;
	exfat_off_t fat_offset;

	if (buf == NULL)
		return;
	fill_pattern(buf, chunk, 3);
	a = create_file("/order-a.bin");
	b = create_file("/order-b.bin");
	CHECK(a != NULL && b != NULL, "create the two files");
	if (a == NULL || b == NULL)
	{
		free(buf);
		return;
	}
	CHECK(write_at(a, buf, chunk, 0) == 0, "write first cluster of a");
	CHECK(write_at(b, buf, chunk, 0) == 0, "write b, so a cannot stay contiguous");
	CHECK(write_at(a, buf, chunk, chunk) == 0, "grow a into a later cluster");
	close_file(a);
	close_file(b);

	CHECK(exfat_lookup(&ef, &a, "/order-a.bin") == 0, "lookup a again");
	if (a == NULL)
	{
		free(buf);
		return;
	}
	CHECK(a->is_contiguous == false, "a is not contiguous");
	CHECK(exfat_truncate(&ef, a, 100, true) == 0, "truncate a to 100");
	CHECK(exfat_generic_pread(&ef, ef.root, &meta, sizeof(meta),
			a->entry_offset + sizeof(struct exfat_entry)) ==
			(ssize_t) sizeof(meta), "read the directory entry");
	CHECK(le64_to_cpu(meta.size) == 100,
			"directory entry already says 100, not the old size");
	fat_offset = ((exfat_off_t) le32_to_cpu(ef.sb->fat_sector_start)
			<< ef.sb->sector_bits) +
			(exfat_off_t) a->start_cluster * sizeof(cluster_t);
	CHECK(exfat_pread(ef.dev, &next, sizeof(next), fat_offset) ==
			(ssize_t) sizeof(next), "read the FAT entry");
	CHECK(le32_to_cpu(next) == EXFAT_CLUSTER_END,
			"the FAT chain is already cut");
	close_file(a);
	free(buf);
}

/* Creating a file must write the allocation bitmap before the directory
   entry that names the new cluster. */
static void sc_writeorder(void)
{
	size_t chunk = CLUSTER_SIZE(*ef.sb);
	unsigned char* buf = malloc(chunk);
	struct exfat_node* node;
	exfat_off_t bitmap;
	exfat_off_t entry;
	int bitmap_at = -1;
	int entry_at = -1;
	int i;

	if (buf == NULL)
		return;
	fill_pattern(buf, chunk, 9);
	node = create_file("/writeorder.bin");
	CHECK(node != NULL, "create");
	if (node == NULL)
	{
		free(buf);
		return;
	}
	CHECK(write_at(node, buf, chunk, 0) == 0, "write one cluster");
	bitmap = exfat_c2o(&ef, ef.cmap.start_cluster);
	entry = exfat_c2o(&ef, ef.root->start_cluster) + node->entry_offset;
	exfat_pwrite_log_reset();
	close_file(node);
	for (i = 0; i < exfat_pwrite_log_n; i++)
	{
		if (bitmap_at < 0 && exfat_pwrite_log[i] == bitmap)
			bitmap_at = i;
		if (entry_at < 0 && exfat_pwrite_log[i] == entry)
			entry_at = i;
	}
	CHECK(bitmap_at >= 0, "bitmap was written");
	CHECK(entry_at >= 0, "directory entry was written");
	CHECK(bitmap_at < entry_at, "bitmap is written before the directory entry");
	free(buf);
}

/* The last cluster of the heap is a valid cluster number. A used-sector
   walk that stops at cluster_count never reports it. */
static void sc_usedlast(void)
{
	cluster_t last = ef.cmap.size - 1 + EXFAT_FIRST_DATA_CLUSTER;
	exfat_off_t sector = ((exfat_off_t)
			(last - EXFAT_FIRST_DATA_CLUSTER) << ef.sb->spc_bits) +
			le32_to_cpu(ef.sb->cluster_sector_start);
	exfat_off_t a = 0;
	exfat_off_t b = 0;
	int covered = 0;

	BMAP_SET(ef.cmap.chunk, ef.cmap.size - 1);
	while (exfat_find_used_sectors(&ef, &a, &b) == 0)
	{
		if (a <= sector && sector <= b)
			covered = 1;
	}
	BMAP_CLR(ef.cmap.chunk, ef.cmap.size - 1);
	CHECK(covered, "the last cluster's sector is reported");
}

/* A bitmap write that fails must not be followed by a clean VolumeFlags. */
static void sc_dirtyflag(void)
{
	FILE* image;
	unsigned char flag[2];
	uint32_t i;
	int found = 0;

	for (i = 0; i < ef.cmap.size; i++)
	{
		if (BMAP_GET(ef.cmap.chunk, i) == 0)
		{
			BMAP_SET(ef.cmap.chunk, i);
			ef.cmap.dirty = true;
			found = 1;
			break;
		}
	}
	CHECK(found, "a free cluster can be marked");
	CHECK(exfat_soil_super_block(&ef) == 0, "VolumeDirty is set before the failure");
	exfat_fail_data_pwrite = 1;
	exfat_unmount(&ef);
	exfat_fail_data_pwrite = 0;
	did_unmount = 1;

	image = fopen(image_path, "rb");
	CHECK(image != NULL, "reopen the image");
	if (image == NULL)
		return;
	CHECK(fseek(image, 0x6a, SEEK_SET) == 0, "seek to VolumeFlags");
	CHECK(fread(flag, 1, 2, image) == 2, "read VolumeFlags");
	fclose(image);
	CHECK((flag[0] & EXFAT_STATE_MOUNTED) != 0,
			"VolumeDirty stays set when the bitmap write fails");
}

/* A dirty node whose flush fails must not make unmount abort. The error
   is reported and VolumeDirty stays set. */
static void sc_dirtynode(void)
{
	size_t chunk = CLUSTER_SIZE(*ef.sb);
	unsigned char* buf = calloc(1, chunk);
	struct exfat_node* node;
	FILE* image;
	unsigned char flag[2];
	int errors_before;

	CHECK(buf != NULL, "buffer");
	if (buf == NULL)
		return;
	node = create_file("/dirty-node.bin");
	CHECK(node != NULL, "create");
	if (node == NULL)
	{
		free(buf);
		return;
	}
	CHECK(write_at(node, buf, chunk, 0) == 0, "write one cluster");
	CHECK(node->is_dirty, "the node is still dirty");
	CHECK(exfat_soil_super_block(&ef) == 0, "VolumeDirty is set");
	errors_before = exfat_errors;
	exfat_fail_data_pwrite = 1;
	exfat_unmount(&ef);
	exfat_fail_data_pwrite = 0;
	did_unmount = 1;
	free(buf);
	CHECK(exfat_errors > errors_before, "the failed flush is reported");

	image = fopen(image_path, "rb");
	CHECK(image != NULL, "reopen the image");
	if (image == NULL)
		return;
	CHECK(fseek(image, 0x6a, SEEK_SET) == 0, "seek to VolumeFlags");
	CHECK(fread(flag, 1, 2, image) == 2, "read VolumeFlags");
	fclose(image);
	CHECK((flag[0] & EXFAT_STATE_MOUNTED) != 0,
			"VolumeDirty stays set when a dirty node cannot be flushed");
}

/* Growing a directory writes the allocation bitmap before the new cluster. */
static void sc_dirorder(void)
{
	char name[32];
	int i;
	int grew = 0;

	for (i = 0; i < 80 && !grew; i++)
	{
		uint64_t before = ef.root->size;
		cluster_t last = ef.root->start_cluster;
		exfat_off_t bitmap;
		exfat_off_t dirbyte;
		int bitmap_at = -1;
		int dir_at = -1;
		int n;
		uint32_t guard;

		snprintf(name, sizeof(name), "/g%02d.bin", i);
		exfat_pwrite_log_reset();
		CHECK(exfat_mknod(&ef, name) == 0, "create %s", name);
		if (ef.root->size <= before)
			continue;
		grew = 1;
		if (ef.root->is_contiguous)
		{
			uint32_t count = (uint32_t) (ef.root->size /
					CLUSTER_SIZE(*ef.sb));
			if (count > 0)
				last = ef.root->start_cluster + count - 1;
		}
		else
		{
			for (guard = 0; guard < ef.cmap.size; guard++)
			{
				cluster_t next = exfat_next_cluster(&ef, ef.root, last);
				if (next == EXFAT_CLUSTER_END ||
						CLUSTER_INVALID(*ef.sb, next))
					break;
				last = next;
			}
		}
		bitmap = exfat_c2o(&ef, ef.cmap.start_cluster);
		dirbyte = exfat_c2o(&ef, last);
		for (n = 0; n < exfat_pwrite_log_n; n++)
		{
			if (bitmap_at < 0 && exfat_pwrite_log[n] == bitmap)
				bitmap_at = n;
			if (dir_at < 0 && exfat_pwrite_log[n] == dirbyte)
				dir_at = n;
		}
		CHECK(bitmap_at >= 0, "growing a directory writes the bitmap");
		CHECK(dir_at >= 0, "the new directory cluster is written");
		CHECK(bitmap_at < dir_at,
				"bitmap is written before the new directory cluster");
	}
	CHECK(grew, "the root directory grew");
}

/* ------------------------------------------------------------------ */
/* interruption and persistent write failure                          */
/* ------------------------------------------------------------------ */

static char work_path[512];

static int copy_file(const char* from, const char* to)
{
	FILE* in = fopen(from, "rb");
	FILE* out;
	char* buf;
	size_t n;

	if (in == NULL)
		return -1;
	out = fopen(to, "wb");
	if (out == NULL)
	{
		fclose(in);
		return -1;
	}
	buf = malloc(1024 * 1024);
	if (buf == NULL)
	{
		fclose(in);
		fclose(out);
		return -1;
	}
	while ((n = fread(buf, 1, 1024 * 1024, in)) > 0)
	{
		if (fwrite(buf, 1, n, out) != n)
		{
			free(buf);
			fclose(in);
			fclose(out);
			return -1;
		}
	}
	free(buf);
	fclose(in);
	return fclose(out) == 0 ? 0 : -1;
}

static void child_must(int cond)
{
	if (!cond)
		_exit(2);
}

static void child_write_op(void)
{
	struct exfat_node* node = NULL;
	size_t chunk = CLUSTER_SIZE(*ef.sb);
	unsigned char* buf = calloc(1, chunk);

	child_must(buf != NULL);
	if (exfat_mknod(&ef, "/persist.bin") == 0)
		exfat_lookup(&ef, &node, "/persist.bin");
	if (node != NULL)
	{
		(void) exfat_generic_pwrite(&ef, node, buf, chunk, 0);
		(void) exfat_flush_node(&ef, node);
		exfat_put_node(&ef, node);
	}
	free(buf);
}

static void child_shrink_setup(void)
{
	size_t chunk = CLUSTER_SIZE(*ef.sb);
	unsigned char* buf = calloc(1, chunk);
	struct exfat_node* a;
	struct exfat_node* b;

	child_must(buf != NULL);
	child_must(exfat_mknod(&ef, "/order-a.bin") == 0);
	child_must(exfat_lookup(&ef, &a, "/order-a.bin") == 0);
	child_must(exfat_mknod(&ef, "/order-b.bin") == 0);
	child_must(exfat_lookup(&ef, &b, "/order-b.bin") == 0);
	child_must(exfat_generic_pwrite(&ef, a, buf, chunk, 0) == (ssize_t) chunk);
	child_must(exfat_generic_pwrite(&ef, b, buf, chunk, 0) == (ssize_t) chunk);
	child_must(exfat_generic_pwrite(&ef, a, buf, chunk, chunk) ==
			(ssize_t) chunk);
	child_must(exfat_flush_node(&ef, a) == 0);
	child_must(exfat_flush_node(&ef, b) == 0);
	exfat_put_node(&ef, a);
	exfat_put_node(&ef, b);
	free(buf);
}

static void child_shrink_op(void)
{
	struct exfat_node* a = NULL;

	if (exfat_lookup(&ef, &a, "/order-a.bin") != 0)
		return;
	(void) exfat_truncate(&ef, a, 100, true);
	(void) exfat_flush_node(&ef, a);
	exfat_put_node(&ef, a);
}

static void child_body(int op, int cut_at, int exit_mode)
{
	exfat_fail_data_pwrite = 0;
	exfat_pwrite_cut_at = 0;
	exfat_pwrite_cut_exit = 0;
	exfat_pwrite_cut_reset();
	if (exfat_mount(&ef, work_path, "") != 0)
		_exit(2);
	if (exfat_soil_super_block(&ef) != 0)
		_exit(2);
	if (op == 1)
		child_shrink_setup();
	exfat_pwrite_cut_reset();
	exfat_pwrite_cut_at = cut_at;
	exfat_pwrite_cut_exit = exit_mode;
	if (op == 0)
		child_write_op();
	else
		child_shrink_op();
	exfat_unmount(&ef);
	if (cut_at == 0)
		_exit(exfat_data_pwrite_count);
	if (exfat_errors == 0)
		_exit(4);
	_exit(0);
}

static int run_child(int op, int cut_at, int exit_mode)
{
	pid_t pid;
	int status;

	fflush(stdout);
	fflush(stderr);
	pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0)
		child_body(op, cut_at, exit_mode);
	if (waitpid(pid, &status, 0) < 0)
		return -1;
	return status;
}

/* The recorded size must not run past clusters the bitmap still calls
   allocated. A longer chain is allowed: that is the window after the
   directory entry and before the FAT cut. */
static int entry_chain_covers_size(struct exfat* fs, struct exfat_node* node)
{
	uint64_t cluster_size = CLUSTER_SIZE(*fs->sb);
	uint32_t need = 0;
	uint32_t count = 0;
	uint32_t limit = le32_to_cpu(fs->sb->cluster_count);
	cluster_t c;

	if (node->attrib & EXFAT_ATTRIB_DIR)
		return 1;
	if (node->size > 0)
		need = (uint32_t) ((node->size + cluster_size - 1) / cluster_size);
	if (node->start_cluster == EXFAT_CLUSTER_FREE)
		return need == 0;
	if (CLUSTER_INVALID(*fs->sb, node->start_cluster))
		return 0;
	c = node->start_cluster;
	if (node->is_contiguous)
	{
		uint32_t i;
		for (i = 0; i < need; i++)
		{
			if (CLUSTER_INVALID(*fs->sb, c))
				return 0;
			if (BMAP_GET(fs->cmap.chunk,
					c - EXFAT_FIRST_DATA_CLUSTER) == 0)
				return 0;
			c++;
		}
		return 1;
	}
	while (count < limit)
	{
		if (c == EXFAT_CLUSTER_END)
			break;
		if (c == EXFAT_CLUSTER_FREE || CLUSTER_INVALID(*fs->sb, c))
			return 0;
		if (BMAP_GET(fs->cmap.chunk, c - EXFAT_FIRST_DATA_CLUSTER) == 0)
			return 0;
		count++;
		if (need > 0 && count >= need)
			return 1;
		c = exfat_next_cluster(fs, node, c);
	}
	return count >= need;
}

static int inspect_image(const char* path, int* dirty, int* covers)
{
	struct exfat fs;
	struct exfat_node* node;

	if (exfat_mount(&fs, path, "ro") != 0)
		return -1;
	*dirty = (le16_to_cpu(fs.sb->volume_state) & EXFAT_STATE_MOUNTED) != 0;
	*covers = 1;
	for (node = fs.root->child; node != NULL; node = node->next)
	{
		if (!entry_chain_covers_size(&fs, node))
			*covers = 0;
	}
	exfat_unmount(&fs);
	return 0;
}

static void check_cut(int op, int cut, int exit_mode, int expect_status,
		int expect_dirty)
{
	int status = run_child(op, cut, exit_mode);
	int dirty = 0;
	int covers = 0;
	const char* mode = exit_mode ? "interrupt" : "fail";

	CHECK(status >= 0, "fork");
	if (status < 0)
		return;
	if (WIFSIGNALED(status))
	{
		CHECK(0, "%s op %d cut %d died on signal %d",
				mode, op, cut, WTERMSIG(status));
		return;
	}
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == expect_status,
			"%s op %d cut %d exit %d, expected %d",
			mode, op, cut,
			WIFEXITED(status) ? WEXITSTATUS(status) : -1, expect_status);
	CHECK(inspect_image(work_path, &dirty, &covers) == 0,
			"%s op %d cut %d remounts", mode, op, cut);
	CHECK(covers, "%s op %d cut %d keeps the entry inside its chain",
			mode, op, cut);
	if (expect_dirty >= 0)
		CHECK(dirty == expect_dirty,
				"%s op %d cut %d VolumeDirty is %d, expected %d",
				mode, op, cut, dirty, expect_dirty);
}

/* Every data-write boundary of a new file and of a shrink, by dying
   before the write and by failing that write from then on. */
static void sc_persist(void)
{
	char pristine[512];
	int op;

	snprintf(pristine, sizeof(pristine), "%s.pristine", image_path);
	snprintf(work_path, sizeof(work_path), "%s.work", image_path);
	CHECK(copy_file(image_path, pristine) == 0, "save a pristine image");
	for (op = 0; op < 2; op++)
	{
		int status;
		int n;
		int cut;

		CHECK(copy_file(pristine, work_path) == 0, "restore for calibration");
		status = run_child(op, 0, 0);
		CHECK(WIFEXITED(status), "calibration exits");
		if (!WIFEXITED(status))
			continue;
		n = WEXITSTATUS(status);
		CHECK(n > 0 && n < 70, "op %d performs %d data writes", op, n);
		{
			int dirty = 0;
			int covers = 0;

			CHECK(inspect_image(work_path, &dirty, &covers) == 0,
					"calibration remounts");
			CHECK(covers, "a completed op keeps the entry inside its chain");
			CHECK(dirty == 0, "a completed unmount clears VolumeDirty");
		}
		if (n <= 0 || n >= 70)
			continue;
		for (cut = 1; cut <= n; cut++)
		{
			CHECK(copy_file(pristine, work_path) == 0, "restore");
			check_cut(op, cut, 1, 75, 1);
			CHECK(copy_file(pristine, work_path) == 0, "restore");
			/* A failed write that unmount can still flush leaves a clean
			   flag. A failed flush leaves VolumeDirty set. Either is
			   reported; neither may abort or let a size run past its chain. */
			check_cut(op, cut, 0, 0, -1);
		}
	}
	remove(pristine);
	remove(work_path);
}

/* One allocated cluster that no entry names. The checker must report it.
   The harness expects exfatfsck to fail on this image. */
static void sc_leak(void)
{
	uint32_t i;
	int found = 0;

	for (i = 0; i < ef.cmap.size; i++)
	{
		if (BMAP_GET(ef.cmap.chunk, i) == 0)
		{
			BMAP_SET(ef.cmap.chunk, i);
			ef.cmap.dirty = true;
			found = 1;
			break;
		}
	}
	CHECK(found, "a free cluster can be marked");
	CHECK(exfat_flush(&ef) == 0, "the extra allocation reaches the medium");
}

/* ------------------------------------------------------------------ */

static const struct
{
	const char* name;
	void (*fn)(void);
}
scenarios[] =
{
	{ "freecount", sc_freecount },
	{ "small",    sc_small },
	{ "spanning", sc_spanning },
	{ "grow",     sc_grow },
	{ "shrink",   sc_shrink },
	{ "dirs",     sc_dirs },
	{ "rename",   sc_rename },
	{ "delete",   sc_delete },
	{ "names",    sc_names },
	{ "fragment", sc_fragment },
	{ "fill",     sc_fill },
	{ "shrinkorder", sc_shrinkorder },
	{ "writeorder",  sc_writeorder },
	{ "usedlast",    sc_usedlast },
	{ "dirtyflag",   sc_dirtyflag },
	{ "dirtynode",   sc_dirtynode },
	{ "dirorder",    sc_dirorder },
	{ "persist",     sc_persist },
	{ "leak",        sc_leak },
};

int main(int argc, char** argv)
{
	unsigned i;
	int found = 0;

	if (argc != 3)
	{
		printf("usage: fstest <image> <scenario|all>\n");
		printf("scenarios:");
		for (i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++)
			printf(" %s", scenarios[i].name);
		printf("\n");
		return 2;
	}

	image_path = argv[1];
	if (exfat_mount(&ef, argv[1], "") != 0)
	{
		printf("cannot mount %s\n", argv[1]);
		return 2;
	}

	for (i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++)
	{
		if (strcmp(argv[2], "all") == 0 ||
				strcmp(argv[2], scenarios[i].name) == 0)
		{
			found = 1;
			scenarios[i].fn();
		}
	}

	if (!did_unmount)
		exfat_unmount(&ef);

	if (!found)
	{
		printf("unknown scenario '%s'\n", argv[2]);
		return 2;
	}
	return failures == 0 ? 0 : 1;
}
