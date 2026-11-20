/** @file
  Validated ABL memory ranges shared by SEC and DXE.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef PICASSO_BOOT_MEMORY_H_
#define PICASSO_BOOT_MEMORY_H_

#include <Library/MemoryMapLib.h>

#define PICASSO_RANGE_LIMIT  MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT
#define PICASSO_RAM_LIMIT    (64ULL * SIZE_1GB)

typedef struct {
  UINT64  Base;
  UINT64  End; // Exclusive, page aligned.
} PICASSO_MEMORY_RANGE;

typedef struct {
  PICASSO_MEMORY_RANGE  Banks[PICASSO_RANGE_LIMIT];
  PICASSO_MEMORY_RANGE  Reserved[PICASSO_RANGE_LIMIT];
  PICASSO_MEMORY_RANGE  Inputs[2]; // DTB, optional initrd including its last sector.
  UINTN                BankCount;
  UINTN                ReservedCount;
  UINTN                InputCount;
} PICASSO_BOOT_MEMORY;

EFI_STATUS
PicassoReadBootMemory (IN CONST VOID *Fdt, OUT PICASSO_BOOT_MEMORY *Memory);

BOOLEAN
PicassoSubtractRange (
  IN OUT PICASSO_MEMORY_RANGE *Ranges,
  IN OUT UINTN               *Count,
  IN     PICASSO_MEMORY_RANGE Cut
  );

EFI_STATUS
PicassoPrepareMemoryMap (IN CONST VOID *Fdt);

#endif
