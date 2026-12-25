##
#  Copyright (c) 2011 - 2022, ARM Limited. All rights reserved.
#  Copyright (c) 2014, Linaro Limited. All rights reserved.
#  Copyright (c) 2015 - 2020, Intel Corporation. All rights reserved.
#  Copyright (c) 2018, Bingxing Wang. All rights reserved.
#  Copyright (c) Microsoft Corporation.
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

################################################################################
#
# Defines Section - statements that will be processed to create a Makefile.
#
################################################################################
[Defines]
  PLATFORM_NAME                  = dodge
  PLATFORM_GUID                  = FA3B7E2A-4F73-4C78-BBF2-1D8E292FFBD7
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/dodgePkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = dodgePkg/dodge.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0

  #
  # 0 = SM8750-AB
  # 1 = SM8750-3-AB
  # 2 = SM8750-AC
  #
  SOC_TYPE                       = 0

!include PakalaPkg/PakalaPkg.dsc.inc

[PcdsFixedAtBuild]
  gSiliciumPkgTokenSpaceGuid.PcdMassStorageFile|{ 0x35, 0x1F, 0xC9, 0x72, 0x94, 0x18, 0x2C, 0x4E, 0x84, 0x76, 0x66, 0xC7, 0x27, 0x51, 0x48, 0xD5 }
  #
  # DDR Memory
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000

  #
  # UEFI Stack
  #
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA760D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  #
  # SMBIOS
  #
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"OnePlus"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"13"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"dodge"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"CPH2653"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"23893"

  #
  # Simple Frame Buffer
  #
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1440
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|3168
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  #
  # Platform PEI
  #
  gQcomPkgTokenSpaceGuid.PcdPlatformType|"LA"

[LibraryClasses]
  #
  # Memory Libraries
  #
  MemoryMapLib|dodgePkg/Library/MemoryMapLib/MemoryMapLib.inf

  #
  # QCOM Libraries
  #
  ConfigurationMapLib|dodgePkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf
  PlatformBootManagerLib|dodgePkg/BootMenu/BootMenu.inf
  DeviceBootManagerLib|dodgePkg/Library/DeviceBootManagerLib/DeviceBootManagerLib.inf
  PlatformBootOptionsLib|dodgePkg/Library/PlatformBootOptionsLib/PlatformBootOptionsLib.inf
  WindowsKernelPatchLib|dodgePkg/Library/WindowsKernelPatchLib/WindowsKernelPatchLib.inf
  ResetSystemLib|dodgePkg/Library/ResetSystemLib/ResetSystemLib.inf
  HwResetSystemLib|dodgePkg/Library/ResetSystemLib/ResetSystemLib.inf

[Components]
  ArmPkg/Drivers/CpuDxe/CpuDxe.inf {
    <LibraryClasses>
      CpuExceptionHandlerLib|dodgePkg/Library/CpuExceptionHandlerLib/CpuExceptionHandlerLib.inf
  }
  ArmPkg/Drivers/ArmGicDxe/ArmGicDxe.inf {
    <BuildOptions>
      *_CLANGPDB_AARCH64_CC_FLAGS = -DHUMMER_GIC_MASK_UNHANDLED
  }
  dodgePkg/Applications/WindowsBoot/WindowsBoot.inf
  dodgePkg/AcpiTables/AcpiTables.inf
