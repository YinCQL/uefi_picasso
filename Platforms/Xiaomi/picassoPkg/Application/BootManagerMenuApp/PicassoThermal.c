/** @file
  Read the device's existing TSENS protocol without changing sensor settings.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#include "PicassoThermal.h"

// ABI of picasso's BOOT.XF.3.3.1 TsensDxe.efi: protocol at RVA 0x6098,
// revision 0x20001, functions at RVA 0x1438/0x1468/0x1498. These functions
// take no This pointer. Temperature values are signed tenths of a degree C.
typedef struct {
  UINT64      Revision;
  EFI_STATUS  (EFIAPI *GetNumSensors)(OUT UINT32 *Count);
  EFI_STATUS  (EFIAPI *GetTemp)(IN UINT32 Sensor, OUT INT32 *Temperature);
  EFI_STATUS  (EFIAPI *GetMaxTemp)(OUT INT32 *Temperature);
} PICASSO_TSENS_PROTOCOL;

STATIC EFI_GUID  mTsensProtocolGuid = {
  0xE8D644E6, 0x47AE, 0xDA4E, { 0x9D, 0x3C, 0xDA, 0xB8, 0x24, 0x30, 0xEB, 0xF8 }
};

#define PICASSO_TSENS_REVISION     0x20001
#define PICASSO_TSENS_MAX_SENSORS  32

STATIC
VOID
PrintTemperature (
  IN INT32  Temperature
  )
{
  INT64  Magnitude;

  Magnitude = Temperature;
  if (Magnitude < 0) {
    Magnitude = -Magnitude;
  }

  Print (L"%s%ld.%u C", (Temperature < 0) ? L"-" : L"",
    Magnitude / 10, (UINT32)(Magnitude % 10));
}

STATIC
VOID
PrintThermalSample (
  IN PICASSO_TSENS_PROTOCOL  *Tsens,
  IN UINT32                 Count
  )
{
  EFI_STATUS  Status;
  INT32       Temperature;
  UINT32      Sensor;
  UINT32      Readable;

  gST->ConOut->ClearScreen (gST->ConOut);
  Print (L"Picasso Temperature Sensors\n");
  Print (L"Refresh: 1 second. Volume Up / Esc: return to menu.\n\n");
  Print (L"TSENS revision: 0x%lx, sensors: %u\n", Tsens->Revision, Count);
  Print (L"Values in Celsius; sensor numbers follow the vendor BSP.\n\n");

  Readable = 0;
  for (Sensor = 0; Sensor < Count; Sensor++) {
    Status = Tsens->GetTemp (Sensor, &Temperature);
    Print (L"S%02u: ", Sensor);
    if (!EFI_ERROR (Status)) {
      PrintTemperature (Temperature);
      Readable++;
    } else {
      Print (L"%r", Status);
    }

    // Two sensors per row fit the normal 80-column console.
    if (((Sensor & 1) == 0) && (Sensor + 1 < Count)) {
      Print (L"          ");
    } else {
      Print (L"\n");
    }
  }

  Print (L"\nReadable sensors: %u / %u\n", Readable, Count);
}

VOID
PicassoShowThermalSensors (
  VOID
  )
{
  PICASSO_TSENS_PROTOCOL  *Tsens;
  EFI_STATUS             Status;
  EFI_EVENT              Events[2];
  EFI_INPUT_KEY          Key;
  UINTN                  Index;
  UINT32                 Count;

  gST->ConOut->ClearScreen (gST->ConOut);
  Tsens  = NULL;
  Status = gBS->LocateProtocol (&mTsensProtocolGuid, NULL, (VOID **)&Tsens);
  if (EFI_ERROR (Status) || (Tsens == NULL)) {
    Print (L"TSENS protocol unavailable: %r\n", EFI_ERROR (Status) ? Status : EFI_NOT_FOUND);
    goto WaitForReturn;
  }

  if ((Tsens->Revision != PICASSO_TSENS_REVISION) ||
      (Tsens->GetNumSensors == NULL) || (Tsens->GetTemp == NULL)) {
    Print (L"Unsupported TSENS protocol revision: 0x%lx\n", Tsens->Revision);
    goto WaitForReturn;
  }

  Count  = 0;
  Status = Tsens->GetNumSensors (&Count);
  if (EFI_ERROR (Status) || (Count == 0) || (Count > PICASSO_TSENS_MAX_SENSORS)) {
    Print (L"TSENS sensor enumeration failed: %r, count: %u\n", Status, Count);
    goto WaitForReturn;
  }

  Events[0] = gST->ConIn->WaitForKey;
  Status    = gBS->CreateEvent (EVT_TIMER, TPL_CALLBACK, NULL, NULL, &Events[1]);
  if (EFI_ERROR (Status)) {
    Print (L"Temperature refresh timer failed: %r\n", Status);
    goto WaitForReturn;
  }

  Status = gBS->SetTimer (Events[1], TimerPeriodic, 10000000);
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (Events[1]);
    Print (L"Temperature refresh timer failed: %r\n", Status);
    goto WaitForReturn;
  }

  gST->ConIn->Reset (gST->ConIn, FALSE);
  PrintThermalSample (Tsens, Count);
  while (TRUE) {
    Status = gBS->WaitForEvent (2, Events, &Index);
    if (EFI_ERROR (Status)) {
      break;
    }

    if (Index == 1) {
      PrintThermalSample (Tsens, Count);
      continue;
    }

    Status = gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
    // ButtonsDxe can repeat the Power/Enter used to open this page. Use
    // Volume Up for exit, as MassStorage does, so entry cannot also exit.
    if (!EFI_ERROR (Status) &&
        ((Key.ScanCode == SCAN_UP) || (Key.ScanCode == SCAN_ESC))) {
      break;
    }
  }

  gBS->CloseEvent (Events[1]);
  return;

WaitForReturn:
  Print (L"\nVolume Up / Esc: return to menu.\n");
  gST->ConIn->Reset (gST->ConIn, FALSE);
  while (!EFI_ERROR (gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Index))) {
    Status = gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
    if (!EFI_ERROR (Status) &&
        ((Key.ScanCode == SCAN_UP) || (Key.ScanCode == SCAN_ESC))) {
      break;
    }
  }
}
