// SPDX-License-Identifier: BSD-2-Clause
#include "BootMenu.h"

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/DeviceBootManagerLib.h>
#include <Library/PlatformBootManagerLib.h>
#include <Library/MsBootOptionsLib.h>
#include <Library/PrintLib.h>
#include <Library/ResetSystemLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/LoadedImage.h>
#include <Library/DevicePathLib.h>
#include <Protocol/EFIPmicPon.h>

STATIC VOID
FastbootProgress (CONST CHAR16 *Stage, EFI_STATUS Status)
{
  CHAR16 Result[80];
  UnicodeSPrint (Result, sizeof Result, L"Previous operation: %r", Status);
  CONST CHAR16 *CONST Rows[] = { Stage, Result };
  ShowProgress (L"Reboot to fastboot", Rows, ARRAY_SIZE (Rows));
}

STATIC EFI_STATUS
RebootToFastboot (VOID)
{
  EFI_QCOM_PMIC_PON_PROTOCOL *Pon;
  FastbootProgress (L"Locating PMIC PON protocol", EFI_NOT_STARTED);
  EFI_STATUS Status = gBS->LocateProtocol (&gQcomPmicPonProtocolGuid, NULL, (VOID **)&Pon);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (Pon == NULL || Pon->Revision < PMIC_PON_REVISION) {
    return EFI_INCOMPATIBLE_VERSION;
  }

  // On dodge, SOFT_SPARE is the SDAM restart_reason cell, which occupies bits 7:1.
  CONST UINT8 ReasonMask = 0xFE;
  CONST UINT8 BootloaderReason = 0x02 << 1;
  UINT8 Previous;
  FastbootProgress (L"Reading previous restart reason", EFI_SUCCESS);
  Status = Pon->GetSpareReg (0, EFI_PM_PON_SOFT_SPARE, &Previous);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  FastbootProgress (L"Writing bootloader restart reason", Status);
  Status = Pon->SetSpareReg (0, EFI_PM_PON_SOFT_SPARE, BootloaderReason, ReasonMask);
  if (!EFI_ERROR (Status)) {
    UINT8 Readback;
    FastbootProgress (L"Verifying bootloader restart reason", Status);
    Status = Pon->GetSpareReg (0, EFI_PM_PON_SOFT_SPARE, &Readback);
    if (!EFI_ERROR (Status)) {
      if ((Readback & ReasonMask) == BootloaderReason) {
        // Avoid the USB reset callbacks during an immediate bootloader restart.
        FastbootProgress (L"Requesting PSCI warm reset", EFI_SUCCESS);
        ResetWarm ();
        FastbootProgress (L"Warm reset returned; requesting cold reset", EFI_DEVICE_ERROR);
        ResetCold ();
      }
      Status = EFI_DEVICE_ERROR;
    }
  }
  FastbootProgress (L"Reset failed; restoring previous reason", Status);
  EFI_STATUS RestoreStatus = Pon->SetSpareReg (0, EFI_PM_PON_SOFT_SPARE, Previous, ReasonMask);
  return EFI_ERROR (RestoreStatus) ? RestoreStatus : Status;
}

STATIC VOID
PowerMenu (VOID)
{
  enum { Back, Reboot, PowerOff, Fastboot };
  STATIC CONST CHAR16 *CONST Actions[] = { L"Back", L"Reboot", L"Power off", L"Reboot to fastboot" };
  STATIC CONST CHAR16 *CONST Prompts[] = {
    [Reboot] = L"Reboot the device?",
    [PowerOff] = L"Power off the device?",
    [Fastboot] = L"Reboot to bootloader fastboot?"
  };
  STATIC CONST CHAR16 *CONST Confirm[] = { L"Cancel", L"Confirm" };
  UINTN Selected = Back;

  for (;;) {
    UINTN Action = ChooseList (L"Power", Actions, ARRAY_SIZE (Actions), Selected);
    if (Action == Back || Action == MAX_UINTN) {
      return;
    }
    Selected = Action;
    if (ChooseList (Prompts[Action], Confirm, ARRAY_SIZE (Confirm), 0) == 1) {
      if (Action == Fastboot) {
        SetMenuStatus (L"Reboot to fastboot: %r", RebootToFastboot ());
      } else {
        gRT->ResetSystem (Action == Reboot ? EfiResetCold : EfiResetShutdown, EFI_SUCCESS, 0, NULL);
        SetMenuStatus (L"Could not reset the device");
      }
    }
  }
}

STATIC VOID
SystemInfo (VOID)
{
  CHAR16 Slot[48];
  CHAR16 Firmware[100];
  CHAR16 Active = ActiveSlot ();
  if (Active == 0) {
    UnicodeSPrint (Slot, sizeof Slot, L"Android slot unavailable");
  } else {
    UnicodeSPrint (Slot, sizeof Slot, L"Active: %c   boot storage: %c", Active, Active == L'a' ? L'b' : L'a');
  }
  UnicodeSPrint (Firmware, sizeof Firmware, L"UEFI %u.%02u", gST->Hdr.Revision >> 16,
                 gST->Hdr.Revision & 0xFFFF);

  CONST CHAR16 *CONST Rows[] = {
    L"Back", L"USB diagnostics", L"UCSI experimental", L"OnePlus 13 (dodge)", L"Qualcomm SM8750", Slot, Firmware
  };
  UINTN Selection = 0;
  do {
    Selection = ChooseList (L"System information", Rows, ARRAY_SIZE (Rows), Selection);
    if (Selection == 1) {
      ShowUsbDiagnostics ();
    } else if (Selection == 2) {
      ShowUcsiDiagnostics ();
    }
  } while (Selection != 0 && Selection != MAX_UINTN);
}


STATIC EFI_GUID mWindowsBootGuid = { 0xAAB3207E, 0xC482, 0x4D64, { 0xA5, 0xB9, 0xCC, 0x4B, 0x87, 0x21, 0x4B, 0x35 } };
STATIC EFI_GUID mMassStorageGuid = { 0xFB14ECD8, 0x9432, 0x48B8, { 0xA6, 0x92, 0xAE, 0x4B, 0xC1, 0x9D, 0x56, 0x8B } };

STATIC EFI_STATUS
BootFvApp (
  IN EFI_GUID *AppGuid,
  IN CHAR16 *Name
  )
{
  EFI_LOADED_IMAGE_PROTOCOL *LoadedImage;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH FileNode;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_HANDLE Child;
  EFI_STATUS Status;

  (VOID)Name;
  Status = gBS->HandleProtocol (gImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&LoadedImage);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  EfiInitializeFwVolDevicepathNode (&FileNode, AppGuid);
  Path = AppendDevicePathNode (DevicePathFromHandle (LoadedImage->DeviceHandle), (EFI_DEVICE_PATH_PROTOCOL *)&FileNode);
  if (Path == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  Status = gBS->LoadImage (TRUE, gImageHandle, Path, NULL, 0, &Child);
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->StartImage (Child, NULL, NULL);
  return Status;
}

STATIC EFI_STATUS
BootWindows (VOID)
{
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0;
  UINTN Found = 0;
  EFI_HANDLE BootChild = NULL;
  EFI_STATUS Status;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    BootLog (L"FS locate: %r", Status);
    return Status;
  }
  BootLog (L"FS handles: %u", (UINT32)Count);
  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_DEVICE_PATH_PROTOCOL *Path = FileDevicePath (Handles[Index], L"\\EFI\\BOOT\\BOOTAA64.EFI");
    EFI_HANDLE Child;
    if (Path == NULL) {
      continue;
    }
    Status = gBS->LoadImage (TRUE, gImageHandle, Path, NULL, 0, &Child);
    FreePool (Path);
    if (!EFI_ERROR (Status)) {
      Found++;
      if (BootChild == NULL) {
        BootChild = Child;
      } else {
        gBS->UnloadImage (Child);
      }
    }
  }
  BootLog (L"bootaa64 on FS: %u", (UINT32)Found);
  FreePool (Handles);
  if (BootChild != NULL) {
    EFI_STATUS StartStatus = gBS->StartImage (BootChild, NULL, NULL);
    BootLog (L"bootmgr start: %r", StartStatus);
    gBS->UnloadImage (BootChild);
  }
  return BootFvApp (&mWindowsBootGuid, L"Windows Boot");
}

STATIC EFI_STATUS
BootMassStorage (VOID)
{
  EfiEventGroupSignal (&gUsbControllerInitGuid);
  EfiBootManagerConnectAll ();
  return BootFvApp (&mMassStorageGuid, L"USB Mass Storage");
}

VOID EFIAPI
PlatformBootManagerBdsEntry (VOID)
{
  DeviceBootManagerBdsEntry ();
}

VOID EFIAPI
PlatformBootManagerBeforeConsole (VOID)
{
  STATIC CONST CHAR16 *CONST Entries[] = {
    L"Boot Android", L"Boot Windows", L"Boot recovery", L"Boot temporary image from USB", L"USB mass storage", L"System information", L"Reboot / power off"
  };

  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  if (EFI_ERROR (ScreenInit ())) {
    CpuDeadLoop ();
  }

  EFI_STATUS HandoffStatus = AndroidInit ();
  EfiEventGroupSignal (&gEfiEndOfDxeEventGroupGuid);
  EfiBootManagerDispatchDeferredImages ();

  UINTN Selected = 0;
  UINT32 TimeoutSeconds = 0;
  for (;;) {
    UINTN Action = ChooseListWithTimeout (L"OnePlus 13 boot menu", Entries, ARRAY_SIZE (Entries),
                                         Selected, TimeoutSeconds);
    TimeoutSeconds = 0;
    if (Action == MAX_UINTN) {
      continue;
    }
    Selected = Action;
    if (Action == 0 || Action == 2) {
      EFI_STATUS Status = HandoffStatus;
      if (!EFI_ERROR (Status)) {
        BootLog (L"Connecting storage drivers");
        EfiBootManagerConnectAll ();
        Status = BootAndroid (Action == 2, NULL, 0);
      }
      SetMenuStatus (L"%s: %r", Action == 2 ? L"Recovery" : L"Android", Status);
    } else if (Action == 1) {
      BootLog (L"Connecting storage drivers");
      EfiBootManagerConnectAll ();
      SetMenuStatus (L"Windows: %r", BootWindows ());
    } else if (Action == 3) {
      BrowseUsb ();
    } else if (Action == 4) {
      SetMenuStatus (L"USB mass storage: %r", BootMassStorage ());
    } else if (Action == 5) {
      SystemInfo ();
    } else {
      PowerMenu ();
    }
  }
}

// The menu takes over before BDS connects the graphical console.
VOID EFIAPI PlatformBootManagerAfterConsole (VOID) {}
VOID EFIAPI PlatformBootManagerWaitCallback (UINT16 TimeoutRemain) {}
VOID EFIAPI PlatformBootManagerUnableToBoot (VOID) {}
VOID EFIAPI PlatformBootManagerProcessBootCompletion (EFI_BOOT_MANAGER_LOAD_OPTION *BootOption) {}
VOID EFIAPI PlatformBootManagerPriorityBoot (UINT16 **BootNext) {}
VOID EFIAPI PlatformBootManagerDeadloop (VOID) {}
VOID EFIAPI PlatformBootManagerOnDemandConInConnect (VOID) {}
