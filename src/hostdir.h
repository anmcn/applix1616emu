/* Listing host directories for a file chooser (the settings panel). Kept
 * apart from the toolkit; a port to another host changes hostdir.c. */
#ifndef HOSTDIR_H
#define HOSTDIR_H

#include <stdbool.h>
#include <stddef.h>

typedef struct hostdir_entry {
    char *name;
    bool dir;
    long long size; /* bytes; 0 for a directory */
} hostdir_entry;

/* The entries of DIR: ".." first (except at the root), then directories,
 * then files, each by name; hidden ones left out. Returns the count, or -1. */
int hostdir_list(const char *dir, hostdir_entry **out);
void hostdir_free(hostdir_entry *e, int n);
/* An absolute, clean form of PATH in buf (it need not exist); false if too long. */
bool hostdir_abs(const char *path, char *buf, size_t n);
/* The directory to start a chooser in for a setting whose value is CUR:
 * its directory if that exists, else $APPLIX_DISKS (the disk library), else
 * the current directory. */
void hostdir_start(const char *cur, char *buf, size_t n);
/* DIR/NAME, with ".." going up a level. */
void hostdir_join(const char *dir, const char *name, char *buf, size_t n);

#endif
