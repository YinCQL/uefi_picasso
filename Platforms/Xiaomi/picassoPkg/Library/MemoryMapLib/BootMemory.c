/** @file
  Parse ABL banks, reservations and input buffers before memory is allocated.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/FdtLib.h>
#include <Library/PicassoBootMemory.h>

#define PAGE_MASK  (SIZE_4KB - 1ULL)

STATIC BOOLEAN
Enabled (CONST VOID *Fdt, INT32 Node)
{
  INT32        Length;
  CONST CHAR8  *Status = FdtGetProp (Fdt, Node, "status", &Length);
  return Status == NULL ||
         (Length == 3 && CompareMem (Status, "ok", 3) == 0) ||
         (Length == 5 && CompareMem (Status, "okay", 5) == 0);
}

STATIC UINT32
Cells (CONST VOID *Fdt, INT32 Node, CONST CHAR8 *Name, UINT32 Default)
{
  INT32       Length;
  CONST VOID  *Value = FdtGetProp (Fdt, Node, Name, &Length);
  if (Value == NULL) {
    return Default;
  }
  if (Length != sizeof (UINT32)) {
    return 0;
  }
  return Fdt32ToCpu (ReadUnaligned32 (Value));
}

STATIC UINT64
ReadCells (CONST VOID *Value, UINT32 Count)
{
  return Count == 2 ? Fdt64ToCpu (ReadUnaligned64 (Value)) :
                      Fdt32ToCpu (ReadUnaligned32 (Value));
}

STATIC BOOLEAN
AppendRange (
  PICASSO_MEMORY_RANGE *Ranges, UINTN *Count, UINT64 Base, UINT64 Size,
  BOOLEAN Reserve
  )
{
  UINT64 End;
  if (Size == 0) {
    return TRUE;
  }
  if (Size > MAX_UINT64 - Base || *Count == PICASSO_RANGE_LIMIT) {
    return FALSE;
  }
  End = Base + Size;
  if (Reserve) {
    if (End > MAX_UINT64 - PAGE_MASK) {
      return FALSE;
    }
    Base &= ~PAGE_MASK;
    End = (End + PAGE_MASK) & ~PAGE_MASK;
  } else if ((Base | End) & PAGE_MASK) {
    return FALSE;
  }
  Ranges[(*Count)++] = (PICASSO_MEMORY_RANGE){Base, End};
  return TRUE;
}

STATIC BOOLEAN
RegRanges (
  CONST VOID *Fdt, INT32 Node, UINT32 AddressCells, UINT32 SizeCells,
  PICASSO_MEMORY_RANGE *Ranges, UINTN *Count, BOOLEAN Reserve
  )
{
  INT32        Length;
  UINT32       Step = (AddressCells + SizeCells) * sizeof (UINT32);
  CONST UINT8  *Reg = FdtGetProp (Fdt, Node, "reg", &Length);
  if (Reg == NULL) {
    // Linux reusable pools without reg are allocated later by Linux, not ABL
    // carveouts. A fixed/dynamic no-map reservation without an address is unsafe.
    return FdtGetProp (Fdt, Node, "size", &Length) == NULL ||
           (FdtGetProp (Fdt, Node, "reusable", &Length) != NULL &&
            FdtGetProp (Fdt, Node, "no-map", &Length) == NULL);
  }
  if (Length <= 0 || (Length % Step) != 0) {
    return FALSE;
  }
  for (INT32 At = 0; At < Length; At += Step) {
    if (!AppendRange (Ranges, Count, ReadCells (Reg + At, AddressCells),
                      ReadCells (Reg + At + AddressCells * 4, SizeCells), Reserve)) {
      return FALSE;
    }
  }
  return TRUE;
}

BOOLEAN
PicassoSubtractRange (
  IN OUT PICASSO_MEMORY_RANGE *Ranges, IN OUT UINTN *Count,
  IN PICASSO_MEMORY_RANGE Cut
  )
{
  PICASSO_MEMORY_RANGE Out[PICASSO_RANGE_LIMIT];
  UINTN               Used = 0;
  for (UINTN I = 0; I < *Count; I++) {
    PICASSO_MEMORY_RANGE R = Ranges[I];
    if (R.End <= Cut.Base || R.Base >= Cut.End) {
      if (Used == PICASSO_RANGE_LIMIT) { return FALSE; }
      Out[Used++] = R;
    } else {
      if (R.Base < Cut.Base) {
        if (Used == PICASSO_RANGE_LIMIT) { return FALSE; }
        Out[Used++] = (PICASSO_MEMORY_RANGE){R.Base, Cut.Base};
      }
      if (R.End > Cut.End) {
        if (Used == PICASSO_RANGE_LIMIT) { return FALSE; }
        Out[Used++] = (PICASSO_MEMORY_RANGE){Cut.End, R.End};
      }
    }
  }
  CopyMem (Ranges, Out, Used * sizeof (*Out));
  *Count = Used;
  return TRUE;
}

EFI_STATUS
PicassoReadBootMemory (IN CONST VOID *Fdt, OUT PICASSO_BOOT_MEMORY *Memory)
{
  INT32        Root, Node, Res, Length, Chosen;
  UINT32       Ac, Sc, Total, Offset, StructOffset, StructSize, StringsOffset, StringsSize;
  CONST CHAR8  *Type;
  CONST VOID   *Start, *End;
  INT32        StartLength, EndLength;
  UINT64       Begin, Finish;
  BOOLEAN      Terminated = FALSE;

  ZeroMem (Memory, sizeof (*Memory));
  if (Fdt == NULL || ((UINTN)Fdt & 3) || FdtCheckHeader (Fdt) != 0) {
    return EFI_COMPROMISED_DATA;
  }
  Total = FdtTotalSize (Fdt);
  if (Total < 40 || Total > SIZE_4MB || (UINT64)(UINTN)Fdt > MAX_UINT64 - Total) {
    return EFI_COMPROMISED_DATA;
  }
  StructOffset = Fdt32ToCpu (ReadUnaligned32 ((CONST UINT8 *)Fdt + 8));
  StringsOffset = Fdt32ToCpu (ReadUnaligned32 ((CONST UINT8 *)Fdt + 12));
  StringsSize = Fdt32ToCpu (ReadUnaligned32 ((CONST UINT8 *)Fdt + 32));
  StructSize = Fdt32ToCpu (ReadUnaligned32 ((CONST UINT8 *)Fdt + 36));
  // ABL supplies a version-17 DTB; bounds must hold before libfdt traversal.
  if (Fdt32ToCpu (ReadUnaligned32 ((CONST UINT8 *)Fdt + 20)) < 17 ||
      StructOffset < 40 || (StructOffset & 3) || StructOffset > Total || StructSize > Total - StructOffset ||
      StringsOffset < 40 || StringsOffset > Total || StringsSize > Total - StringsOffset) {
    return EFI_COMPROMISED_DATA;
  }
  Root = FdtPathOffset (Fdt, "/");
  if (Root < 0) { return EFI_COMPROMISED_DATA; }
  Ac = Cells (Fdt, Root, "#address-cells", 2);
  Sc = Cells (Fdt, Root, "#size-cells", 1);
  if ((Ac != 1 && Ac != 2) || (Sc != 1 && Sc != 2)) { return EFI_COMPROMISED_DATA; }
  for (Node = FdtFirstSubnode (Fdt, Root); Node >= 0; Node = FdtNextSubnode (Fdt, Node)) {
    Type = FdtGetProp (Fdt, Node, "device_type", &Length);
    if (Type != NULL && Length == 7 && CompareMem (Type, "memory", 7) == 0 && Enabled (Fdt, Node) &&
        !RegRanges (Fdt, Node, Ac, Sc, Memory->Banks, &Memory->BankCount, FALSE)) {
      return EFI_COMPROMISED_DATA;
    }
  }
  if (Node != -1 || Memory->BankCount == 0) { return EFI_COMPROMISED_DATA; }
  for (UINTN I = 0; I < Memory->BankCount; I++) {
    PICASSO_MEMORY_RANGE R = Memory->Banks[I];
    if (R.Base < 0x80000000ULL || R.End > PICASSO_RAM_LIMIT) { return EFI_COMPROMISED_DATA; }
    for (UINTN J = 0; J < I; J++) {
      if (R.Base < Memory->Banks[J].End && R.End > Memory->Banks[J].Base) { return EFI_COMPROMISED_DATA; }
    }
  }
  Res = FdtPathOffset (Fdt, "/reserved-memory");
  if (Res >= 0) {
    UINT32 Rac = Cells (Fdt, Res, "#address-cells", Ac);
    UINT32 Rsc = Cells (Fdt, Res, "#size-cells", Sc);
    if ((Rac != 1 && Rac != 2) || (Rsc != 1 && Rsc != 2)) { return EFI_COMPROMISED_DATA; }
    for (Node = FdtFirstSubnode (Fdt, Res); Node >= 0; Node = FdtNextSubnode (Fdt, Node)) {
      if (Enabled (Fdt, Node) && !RegRanges (Fdt, Node, Rac, Rsc, Memory->Reserved, &Memory->ReservedCount, TRUE)) {
        return EFI_COMPROMISED_DATA;
      }
    }
    if (Node != -1) { return EFI_COMPROMISED_DATA; }
  } else if (Res != -1) { return EFI_COMPROMISED_DATA; }

  // Header reservations can contain ranges absent from /reserved-memory.
  Offset = Fdt32ToCpu (ReadUnaligned32 ((CONST UINT8 *)Fdt + 16));
  if (Offset < 40 || (Offset & 7)) { return EFI_COMPROMISED_DATA; }
  while (Offset <= Total && Total - Offset >= 16) {
    UINT64 Base = Fdt64ToCpu (ReadUnaligned64 ((CONST UINT8 *)Fdt + Offset));
    UINT64 Size = Fdt64ToCpu (ReadUnaligned64 ((CONST UINT8 *)Fdt + Offset + 8));
    Offset += 16;
    if (Base == 0 && Size == 0) { Terminated = TRUE; break; }
    if (!AppendRange (Memory->Reserved, &Memory->ReservedCount, Base, Size, TRUE)) {
      return EFI_COMPROMISED_DATA;
    }
  }
  if (!Terminated || !AppendRange (Memory->Inputs, &Memory->InputCount, (UINTN)Fdt, Total, TRUE)) {
    return EFI_COMPROMISED_DATA;
  }
  Chosen = FdtPathOffset (Fdt, "/chosen");
  if (Chosen >= 0) {
    Start = FdtGetProp (Fdt, Chosen, "linux,initrd-start", &StartLength);
    End = FdtGetProp (Fdt, Chosen, "linux,initrd-end", &EndLength);
    if (Start != NULL || End != NULL) {
      if (Start == NULL || End == NULL || (StartLength != 4 && StartLength != 8) ||
          (EndLength != 4 && EndLength != 8)) { return EFI_COMPROMISED_DATA; }
      Begin = ReadCells (Start, StartLength / 4);
      Finish = ReadCells (End, EndLength / 4);
      // Some bootloaders publish two equal addresses for an empty ramdisk.
      if (Finish < Begin || Finish - Begin > MAX_UINT64 - 511) { return EFI_COMPROMISED_DATA; }
      if (Finish != Begin) {
        UINT64 Bytes = (Finish - Begin + 511) & ~511ULL;
        if (!AppendRange (Memory->Inputs, &Memory->InputCount, Begin, Bytes, TRUE)) {
          return EFI_COMPROMISED_DATA;
        }
      }
    }
  } else if (Chosen != -1) { return EFI_COMPROMISED_DATA; }
  for (UINTN I = 0; I < Memory->InputCount; I++) {
    BOOLEAN InBank = FALSE;
    PICASSO_MEMORY_RANGE R = Memory->Inputs[I];
    for (UINTN J = 0; J < Memory->BankCount; J++) {
      if (R.Base >= Memory->Banks[J].Base && R.End <= Memory->Banks[J].End) { InBank = TRUE; break; }
    }
    if (!InBank || !AppendRange (Memory->Reserved, &Memory->ReservedCount, R.Base, R.End - R.Base, TRUE)) {
      return EFI_COMPROMISED_DATA;
    }
  }
  return EFI_SUCCESS;
}
