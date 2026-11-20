/** @file
  Lito watchdog policy and early ABL input protection for picasso.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/IoLib.h>
#include <Library/PlatformSecLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/PicassoBootMemory.h>
#include <Library/DebugLib.h>
#include <Library/BaseLib.h>

extern UINT64 gSecEntryArg0;

VOID
PlatformInitialize (VOID)
{
  EFI_MEMORY_REGION_DESCRIPTOR Timer;
  EFI_STATUS Status;
  // Retain the existing Lito APSS watchdog disable operation.
  if (!EFI_ERROR (LocateMemoryRegionByName ("QTIMER", &Timer))) {
    MmioWrite32 (Timer.Address + 0x10000 + 0x8, 0);
  }
  Status = PicassoPrepareMemoryMap ((CONST VOID *)(UINTN)gSecEntryArg0);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "PICASSOMEM: unsafe ABL memory handoff %r\n", Status));
    CpuDeadLoop ();
  }
}
