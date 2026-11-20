/** @file
  Supplement DRAM without reclaiming the ABL inputs protected by SEC.

  The previous stage (a Linux-style boot loader) passes the physical address
  of a flattened device tree in x0, which SEC keeps in a HOB. Its /memory
  nodes list the real DRAM and its /reserved-memory nodes list what the
  secure side owns. Without the vendor memory manager the firmware only knows
  the few regions of its own memory map, so:

  * DRAM that no firmware region claims and no reserved-memory node covers is
    added to the GCD as system memory, up to a fixed amount;
  * UniXNURamDiskDxe separately publishes the protected initrd
    is published as a read-only block device, so a FAT image in the boot
    image's ramdisk shows up as a normal volume.

  Nothing here depends on a hardware address; every range comes from the DT.
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/PicassoBootMemory.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>



#define MIN_PIECE_SIZE  SIZE_16MB
#define ADD_LIMIT       (8ULL * SIZE_1GB)

STATIC
EFI_STATUS
AddMemory (IN CONST VOID *Fdt)
{
  PICASSO_BOOT_MEMORY              Memory;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR *Map;
  UINTN                           MapCount;
  EFI_STATUS                      Status = PicassoReadBootMemory (Fdt, &Memory);
  UINT64                          Added = 0;
  if (EFI_ERROR (Status)) { return Status; }
  DEBUG ((DEBUG_ERROR, "PICASSOMEM: DT has %u banks, %u reserved ranges, %u inputs\n",
          (UINT32)Memory.BankCount, (UINT32)Memory.ReservedCount, (UINT32)Memory.InputCount));
  Status = gDS->GetMemorySpaceMap (&MapCount, &Map);
  if (EFI_ERROR (Status)) { return Status; }
  for (UINTN I = 0; I < Memory.BankCount && Added < ADD_LIMIT; I++) {
    for (UINTN J = 0; J < MapCount && Added < ADD_LIMIT; J++) {
      PICASSO_MEMORY_RANGE Pieces[PICASSO_RANGE_LIMIT];
      UINTN PieceCount = 1;
      UINT64 Base, End;
      if (Map[J].GcdMemoryType != EfiGcdMemoryTypeNonExistent ||
          Map[J].Length > MAX_UINT64 - Map[J].BaseAddress) { continue; }
      Base = MAX (Memory.Banks[I].Base, Map[J].BaseAddress);
      End = MIN (Memory.Banks[I].End, Map[J].BaseAddress + Map[J].Length);
      if (Base >= End) { continue; }
      Pieces[0] = (PICASSO_MEMORY_RANGE){Base, End};
      for (UINTN K = 0; K < Memory.ReservedCount; K++) {
        if (!PicassoSubtractRange (Pieces, &PieceCount, Memory.Reserved[K])) {
          FreePool (Map);
          return EFI_OUT_OF_RESOURCES;
        }
      }
      for (UINTN K = 0; K < PieceCount && Added < ADD_LIMIT; K++) {
        Base = ALIGN_VALUE (Pieces[K].Base, SIZE_2MB);
        End = Pieces[K].End & ~((UINT64)SIZE_2MB - 1);
        End = MIN (End, Base + ADD_LIMIT - Added);
        if (End <= Base || End - Base < MIN_PIECE_SIZE) { continue; }
        Status = gDS->AddMemorySpace (EfiGcdMemoryTypeSystemMemory, Base, End - Base,
                                     EFI_MEMORY_UC | EFI_MEMORY_WC | EFI_MEMORY_WT | EFI_MEMORY_WB);
        if (!EFI_ERROR (Status)) {
          Status = gDS->SetMemorySpaceAttributes (Base, End - Base, EFI_MEMORY_WB);
          if (EFI_ERROR (Status)) {
            gDS->RemoveMemorySpace (Base, End - Base);
          } else {
            Added += End - Base;
          }
        }
        DEBUG ((DEBUG_ERROR, "PICASSOMEM: system memory 0x%lx-0x%lx %r\n", Base, End - 1, Status));
      }
    }
  }
  FreePool (Map);
  DEBUG ((DEBUG_ERROR, "PICASSOMEM: added 0x%lx bytes of system memory\n", Added));
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
PicassoBootMemoryDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HOB_GUID_TYPE  *Hob;
  UINT64             Dtb;

  Hob = GetFirstGuidHob (&gSiliciumEntryArgHobGuid);
  if (Hob == NULL) {
    DEBUG ((DEBUG_ERROR, "PICASSOMEM: no entry argument HOB\n"));
    return EFI_SUCCESS;
  }

  if (GET_GUID_HOB_DATA_SIZE (Hob) < sizeof (UINT64)) { return EFI_COMPROMISED_DATA; }
  Dtb = ReadUnaligned64 (GET_GUID_HOB_DATA (Hob));
  if ((Dtb == 0) || ((Dtb & 3) != 0) || (FdtCheckHeader ((VOID *)(UINTN)Dtb) != 0)) {
    DEBUG ((DEBUG_ERROR, "PICASSOMEM: x0 0x%lx is not a device tree\n", Dtb));
    return EFI_SUCCESS;
  }

  DEBUG ((DEBUG_ERROR, "PICASSOMEM: device tree at 0x%lx, %u bytes\n", Dtb, (UINT32)FdtTotalSize ((VOID *)(UINTN)Dtb)));

  if (EFI_ERROR (AddMemory ((VOID *)(UINTN)Dtb))) { return EFI_COMPROMISED_DATA; }

  return EFI_SUCCESS;
}
