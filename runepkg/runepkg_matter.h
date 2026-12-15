#ifndef RUNEPKG_MATTER_H
#define RUNEPKG_MATTER_H

#include "utility_matter.h"

#define RUNEPKG_ENTRY_REG UTILITY_ENTRY_REG
#define RUNEPKG_ENTRY_DIR UTILITY_ENTRY_DIR
#define RUNEPKG_ENTRY_SYMLINK UTILITY_ENTRY_SYMLINK
#define RUNEPKG_ENTRY_HARDLINK UTILITY_ENTRY_HARDLINK
#define RUNEPKG_ENTRY_CHR UTILITY_ENTRY_CHR
#define RUNEPKG_ENTRY_BLK UTILITY_ENTRY_BLK
#define RUNEPKG_ENTRY_FIFO UTILITY_ENTRY_FIFO

#define runepkg_matter_strerror utility_matter_strerror
#define runepkg_matter_errno_to_status utility_matter_errno_to_status

#endif /* RUNEPKG_MATTER_H */
