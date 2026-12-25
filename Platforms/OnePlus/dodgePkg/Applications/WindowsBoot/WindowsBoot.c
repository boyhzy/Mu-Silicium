#include <Uefi.h>
#include <PiPei.h>
#include <Guid/Fdt.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MsBootPolicyLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/WindowsKernelPatchLib.h>
#include <Protocol/EFIUsbMsd.h>
#include <Protocol/BlockIo.h>
#include <Protocol/UsbFunctionIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <LinuxPayload.h>
#include <Library/PrintLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include "Pcie0.h"

STATIC EFI_GUID mWinBootDiagGuid = { 0x5b1f3e6a, 0x2c44, 0x4a2e, { 0x9b, 0x1f, 0x3c, 0xd7, 0x55, 0x10, 0xe2, 0x71 } };
STATIC CHAR16 mDiagBuf[1024];
STATIC UINTN  mDiagLen = 0;

STATIC VOID
WinBootFlushDiag (VOID)
{
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
  EFI_FILE_PROTOCOL *Root;
  EFI_FILE_PROTOCOL *File;
  UINTN Size;
  STATIC CONST CHAR16 *CONST Paths[] = { L"\\winboot-diag.txt", L"winboot-diag.txt" };

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    return;
  }
  for (UINTN Index = 0; Index < Count; Index++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }
    for (UINTN P = 0; P < ARRAY_SIZE (Paths); P++) {
      if (!EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Paths[P],
                      EFI_FILE_MODE_CREATE | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_READ, 0))) {
        Size = mDiagLen * sizeof (CHAR16);
        File->Write (File, &Size, mDiagBuf);
        File->Close (File);
        break;
      }
    }
    Root->Close (Root);
  }
  FreePool (Handles);
}

STATIC VOID
WinBootDiag (
  IN CONST CHAR16 *Name,
  IN CONST CHAR16 *Format,
  ...
  )
{
  CHAR16 Buf[200];
  VA_LIST Args;
  VA_START (Args, Format);
  UnicodeVSPrint (Buf, sizeof (Buf), Format, Args);
  VA_END (Args);
  if (mDiagLen + StrLen (Buf) + 4 < ARRAY_SIZE (mDiagBuf)) {
    UnicodeSPrint (mDiagBuf + mDiagLen, sizeof (mDiagBuf) - mDiagLen * sizeof (CHAR16), L"%s\r\n", Buf);
    mDiagLen = StrLen (mDiagBuf);
  }
  gRT->SetVariable ((CHAR16 *)Name, &mWinBootDiagGuid,
    EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
    StrSize (Buf), Buf);
  WinBootFlushDiag ();
}

STATIC VOID
WinBootWriteDiag (
  IN EFI_HANDLE *FileSystems,
  IN UINTN      FileSystemCount
  )
{
  (VOID)FileSystems;
  (VOID)FileSystemCount;
  WinBootFlushDiag ();
}

STATIC EFI_GUID mPayloadGuid = HUMMER_LINUX_PAYLOAD_HOB_GUID;
VOID HummerUpdateCpuSmbios (EFI_HANDLE ImageHandle);

STATIC
EFI_STATUS
BootWindows (
  IN EFI_HANDLE ImageHandle,
  IN EFI_HANDLE FileSystemHandle,
  IN EFI_HANDLE *FileSystems,
  IN UINTN FileSystemCount
  )
{
  EFI_STATUS Status;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_HANDLE Child;

  Path = FileDevicePath (FileSystemHandle, L"\\EFI\\BOOT\\BOOTAA64.EFI");
  if (Path == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  Status = gBS->LoadImage (TRUE, ImageHandle, Path, NULL, 0, &Child);
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    WinBootDiag (L"WBD4", L"Load %r", Status);
  }
  if (!EFI_ERROR (Status)) {
    WinBootDiag (L"WBD4", L"Load ok");
    Pcie0Initialize ();
    MmioWrite32 (0x0F135004, 0);
    MmioWrite32 (0x0F135000, 0x200);
    {
      CONST CHAR8 *Names[] = { "ldob1", "ldob9" };
      CONST UINT32 Voltages[] = { 1800, 3056 };
      CONST UINT32 Offsets[] = { 0, 8, 4 };
      for (UINTN Rail = 0; Rail < ARRAY_SIZE (Names); Rail++) {
        UINT32 Address = CmdDbAddress (Names[Rail]);
        UINT32 Values[] = { Voltages[Rail], 7, 1 };
        if (Address != 0) { RpmhWrite (Address, ARRAY_SIZE (Values), Offsets, Values); }
      }
    }
    FirmwareInitialize (FileSystems, FileSystemCount);
    Status = InstallWindowsKernelPatch ();
    WinBootDiag (L"WBD5", L"Patch %r", Status);
    if (!EFI_ERROR (Status)) {
      HummerUpdateCpuSmbios (ImageHandle);
      Status = gBS->StartImage (Child, NULL, NULL);
      WinBootDiag (L"WBD6", L"Start %r", Status);
    }
    UninstallWindowsKernelPatch ();
    gBS->UnloadImage (Child);
  }
  return Status;
}

STATIC EFI_STATUS
ReservePlatformMemory (VOID)
{
  EFI_MEMORY_DESCRIPTOR *Map = NULL;
  EFI_MEMORY_DESCRIPTOR *Descriptor;
  EFI_PHYSICAL_ADDRESS Start;
  EFI_PHYSICAL_ADDRESS End;
  EFI_PHYSICAL_ADDRESS Limit;
  EFI_PHYSICAL_ADDRESS RamStart;
  EFI_PHYSICAL_ADDRESS RamEnd;
  EFI_HOB_GUID_TYPE *Hob;
  CONST HUMMER_LINUX_PAYLOAD_HOB *Payload;
  CONST VOID *Dtb;
  CONST UINT64 *Ranges;
  EFI_STATUS Status;
  UINTN MapSize = 0;
  UINTN BufferSize;
  UINTN DescriptorSize;
  UINTN MapKey;
  UINTN Offset;
  INT32 Node;
  INT32 Length;
  INT32 Index;
  UINT32 Version;

  Dtb = NULL;
  Hob = GetFirstGuidHob (&mPayloadGuid);
  if (Hob != NULL) {
    if (GET_GUID_HOB_DATA_SIZE (Hob) < sizeof (*Payload)) {
      return EFI_COMPROMISED_DATA;
    }
    Payload = GET_GUID_HOB_DATA (Hob);
    if (Payload->DtbOffset > Payload->SourceSize ||
        Payload->DtbSize > Payload->SourceSize - Payload->DtbOffset) {
      return EFI_COMPROMISED_DATA;
    }
    Dtb = (CONST VOID *)(UINTN)(Payload->SourceStart + Payload->DtbOffset);
    if (FdtCheckHeader (Dtb) != 0 || FdtTotalSize (Dtb) > Payload->DtbSize) {
      return EFI_COMPROMISED_DATA;
    }
  } else {
    Status = EfiGetSystemConfigurationTable (&gFdtTableGuid, (VOID **)&Dtb);
    if (EFI_ERROR (Status) || Dtb == NULL) {
      return EFI_SUCCESS;
    }
    if (FdtCheckHeader (Dtb) != 0) {
      WinBootDiag (L"WBD7", L"fdtcheck fail");
      return EFI_COMPROMISED_DATA;
    }
    WinBootDiag (L"WBD7", L"dtb cfg %p", Dtb);
  }
  Node = -1;
  {
    INT32 Child;
    for (Child = FdtFirstSubnode (Dtb, 0); Child >= 0; Child = FdtNextSubnode (Dtb, Child)) {
      INT32 NameLength = 0;
      CONST CHAR8 *NodeName = FdtGetName (Dtb, Child, &NameLength);
      if (NodeName != NULL && AsciiStrCmp (NodeName, "memory") == 0) {
        Node = Child;
        break;
      }
    }
  }
  WinBootDiag (L"WBD7", L"node %d", Node);
  if (Node < 0) {
    return EFI_COMPROMISED_DATA;
  }
  Ranges = FdtGetProp (Dtb, Node, "reg", &Length);
  WinBootDiag (L"WBD7", L"reg %p len %d", Ranges, Length);
  if (Ranges == NULL || Length <= 0 || Length % 16 != 0) {
    return EFI_COMPROMISED_DATA;
  }
  {
    UINT64 *Sorted;
    UINTN  Count;
    UINTN  Pair;
    Sorted = AllocatePool ((UINTN)Length);
    if (Sorted == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    Count = 0;
    for (Pair = 0; Pair < (UINTN)(Length / 16); Pair++) {
      UINT64 Base = SwapBytes64 (ReadUnaligned64 (&Ranges[Pair * 2]));
      UINT64 Size = SwapBytes64 (ReadUnaligned64 (&Ranges[Pair * 2 + 1]));
      if (Size == 0) {
        continue;
      }
      Sorted[Count * 2] = Base;
      Sorted[Count * 2 + 1] = Size;
      Count++;
    }
    for (UINTN I = 1; I < Count; I++) {
      UINT64 Base = Sorted[I * 2];
      UINT64 Size = Sorted[I * 2 + 1];
      UINTN  J = I;
      while (J > 0 && Sorted[(J - 1) * 2] > Base) {
        Sorted[J * 2] = Sorted[(J - 1) * 2];
        Sorted[J * 2 + 1] = Sorted[(J - 1) * 2 + 1];
        J--;
      }
      Sorted[J * 2] = Base;
      Sorted[J * 2 + 1] = Size;
    }
    for (UINTN I = 0; I < Count * 2; I++) {
      Sorted[I] = SwapBytes64 (Sorted[I]);
    }
    Ranges = Sorted;
    Length = (INT32)(Count * 16);
    WinBootDiag (L"WBD7", L"norm %u", (UINT32)Count);
    if (Count == 0) {
      FreePool (Sorted);
      return EFI_COMPROMISED_DATA;
    }
  }
  RamEnd = 0;
  for (Index = 0; Index < Length / 8; Index += 2) {
    RamStart = SwapBytes64 (ReadUnaligned64 (&Ranges[Index]));
    Limit = SwapBytes64 (ReadUnaligned64 (&Ranges[Index + 1]));
    if (RamStart < RamEnd || Limit == 0 || Limit > MAX_UINT64 - RamStart ||
        ((RamStart | Limit) & EFI_PAGE_MASK) != 0) {
      WinBootDiag (L"WBD7", L"range%u base %lx size %lx prev %lx", (UINT32)(Index / 2), RamStart, Limit, RamEnd);
      return EFI_COMPROMISED_DATA;
    }
    RamEnd = RamStart + Limit;
  }

  Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescriptorSize, &Version);
  while (Status == EFI_BUFFER_TOO_SMALL) {
    if (Map != NULL) {
      FreePool (Map);
    }
    BufferSize = MapSize + 2 * DescriptorSize;
    Map = AllocatePool (BufferSize);
    if (Map == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    MapSize = BufferSize;
    Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescriptorSize, &Version);
  }
  if (!EFI_ERROR (Status)) {
    for (Offset = 0; Offset < MapSize; Offset += DescriptorSize) {
      Descriptor = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Offset);
      if (Descriptor->Type != EfiConventionalMemory) {
        continue;
      }
      Start = Descriptor->PhysicalStart;
      End = Start + EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages);
      for (Index = 0; Start < End; Index += 2) {
        Limit = End;
        RamEnd = End;
        if (Index < Length / 8) {
          RamStart = SwapBytes64 (ReadUnaligned64 (&Ranges[Index]));
          RamEnd = RamStart + SwapBytes64 (ReadUnaligned64 (&Ranges[Index + 1]));
          Limit = MIN (End, RamStart);
        }
        if (Start < Limit) {
          Status = gBS->AllocatePages (
            AllocateAddress, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (Limit - Start), &Start);
          if (EFI_ERROR (Status)) {
            goto done;
          }
        }
        Start = MAX (Start, MIN (End, RamEnd));
      }
    }
  }
done:
  if (Map != NULL) {
    FreePool (Map);
  }
  return Status;
}

EFI_STATUS
EFIAPI
WindowsBootEntry (
  IN EFI_HANDLE ImageHandle,
  IN EFI_SYSTEM_TABLE *SystemTable
  )
{
  EFI_STATUS Status;
  EFI_USB_MSD_PROTOCOL *Msd;
  EFI_USBFN_IO_PROTOCOL *Usb;
  EFI_HANDLE *Handles;
  UINTN Count;
  UINTN Index;
  EFI_DEVICE_PATH_PROTOCOL *DevicePath;

  WinBootDiag (L"WBD0", L"entry");
  Status = ReservePlatformMemory ();
  if (EFI_ERROR (Status)) {
    WinBootDiag (L"WBD1", L"RPM %r", Status);
    return Status;
  }
  WinBootDiag (L"WBD1", L"RPM ok");
  Status = gBS->LocateProtocol (&gEfiUsbMsdProtocolGuid, NULL, (VOID **)&Msd);
  if (!EFI_ERROR (Status) && Msd->StopDevice != NULL) {
    Status = Msd->StopDevice (Msd);
    if (EFI_ERROR (Status) && Status != EFI_NOT_READY) {
      return Status;
    }
  }

  Status = EfiEventGroupSignal (&gUsbControllerInitGuid);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->LocateHandleBuffer (
    ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < Count; Index++) {
      DevicePath = DevicePathFromHandle (Handles[Index]);
      if (DevicePath != NULL && !MsBootPolicyLibIsDevicePathUsb (DevicePath)) {
        gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
      }
    }
    FreePool (Handles);
  }

  Status = gBS->LocateProtocol (&gEfiUsbfnIoProtocolGuid, NULL, (VOID **)&Usb);
  if (!EFI_ERROR (Status) && Usb != NULL) {
    Status = Usb->StartController (Usb);
    if (Status == EFI_ALREADY_STARTED) {
      Status = EFI_SUCCESS;
    }
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Status = gBS->LocateHandleBuffer (
    ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  WinBootDiag (L"WBD2", L"FS %u", (UINT32)Count);
  Status = EFI_NOT_FOUND;
  for (Index = 0; Index < Count; Index++) {
    DevicePath = DevicePathFromHandle (Handles[Index]);
    if (DevicePath == NULL || MsBootPolicyLibIsDevicePathUsb (DevicePath)) {
      continue;
    }
    WinBootDiag (L"WBD3", L"FS%u", (UINT32)Index);
    Status = BootWindows (ImageHandle, Handles[Index], Handles, Count);
    if (!EFI_ERROR (Status)) {
      break;
    }
  }

  WinBootWriteDiag (Handles, Count);
  FreePool (Handles);
  return Status;
}
