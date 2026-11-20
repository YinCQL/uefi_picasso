/** @file
  Publish validated GOP geometry for the early screen log, without drawing.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/BaseLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/FrameBufferHandoff.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/GraphicsOutput.h>

STATIC EFI_EVENT mGopEvent;
STATIC VOID *mGopRegistration;

STATIC VOID
EFIAPI
PublishGeometry (IN EFI_EVENT Event, IN VOID *Context)
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  EFI_MEMORY_REGION_DESCRIPTOR Region = {0};
  volatile FB_HANDOFF *Handoff;
  UINT64 Bytes, Offset;
  EFI_STATUS Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || Gop->Mode == NULL || Gop->Mode->Info == NULL ||
      Gop->Mode->SizeOfInfo < sizeof (*Gop->Mode->Info)) { return; }
  LocateMemoryRegionByName ("Display Reserved", &Region);
  LocateMemoryRegionByName ("Display_Reserved", &Region);
  if (Region.Address == 0 || Region.Length < FB_HANDOFF_OFFSET ||
      Region.Length > MAX_UINT64 - Region.Address) { return; }
  Handoff = (volatile FB_HANDOFF *)(UINTN)(Region.Address + Region.Length - FB_HANDOFF_OFFSET);
  Handoff->Magic = 0;
  MemoryFence ();
  // The logger draws four-byte black/white pixels in either standard GOP format.
  if ((Gop->Mode->Info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor &&
       Gop->Mode->Info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor) ||
      Gop->Mode->FrameBufferBase < Region.Address ||
      Gop->Mode->Info->PixelsPerScanLine < Gop->Mode->Info->HorizontalResolution ||
      Gop->Mode->Info->PixelsPerScanLine > MAX_UINT32 / 4 ||
      Gop->Mode->Info->HorizontalResolution < 6 || Gop->Mode->Info->VerticalResolution < 12) { return; }
  Offset = Gop->Mode->FrameBufferBase - Region.Address;
  Bytes = (UINT64)Gop->Mode->Info->PixelsPerScanLine * 4 * Gop->Mode->Info->VerticalResolution;
  if (Offset > Region.Length - FB_HANDOFF_OFFSET ||
      Bytes > Region.Length - FB_HANDOFF_OFFSET - Offset || Bytes > Gop->Mode->FrameBufferSize) { return; }
  Handoff->Base = Gop->Mode->FrameBufferBase;
  Handoff->Width = Gop->Mode->Info->HorizontalResolution;
  Handoff->Height = Gop->Mode->Info->VerticalResolution;
  Handoff->PitchBytes = Gop->Mode->Info->PixelsPerScanLine * 4;
  MemoryFence ();
  Handoff->Magic = FB_HANDOFF_MAGIC;
  MemoryFence ();
}

EFI_STATUS
EFIAPI
FrameBufferLogDxeEntry (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS Status = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, PublishGeometry, NULL, &mGopEvent);
  if (EFI_ERROR (Status)) { return Status; }
  Status = gBS->RegisterProtocolNotify (&gEfiGraphicsOutputProtocolGuid, mGopEvent, &mGopRegistration);
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mGopEvent);
    return Status;
  }
  // GOP can already exist because SimpleFbDxe is dispatched by APRIORI.
  PublishGeometry (NULL, NULL);
  return EFI_SUCCESS;
}
