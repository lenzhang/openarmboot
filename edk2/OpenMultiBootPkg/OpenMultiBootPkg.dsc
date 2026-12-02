## SPDX-License-Identifier: BSD-2-Clause-Patent
#
# OpenMultiBootPkg platform DSC — builds the reference OpenMultiBootApp
# against generic EDK II (AARCH64 and X64). Build from a workspace whose
# PACKAGES_PATH contains this package directory, e.g.:
#
#   build -a AARCH64 -t GCC -p OpenMultiBootPkg/OpenMultiBootPkg.dsc
#
[Defines]
  PLATFORM_NAME           = OpenMultiBootPkg
  PLATFORM_GUID           = 7B6A5948-3C2D-4E1F-A0B1-C2D3E4F5A607
  PLATFORM_VERSION        = 0.6.0
  DSC_SPECIFICATION       = 0x00010005
  OUTPUT_DIRECTORY        = Build/OpenMultiBootPkg
  SUPPORTED_ARCHITECTURES = AARCH64|X64
  BUILD_TARGETS           = DEBUG|RELEASE
  SKUID_IDENTIFIER        = DEFAULT

[LibraryClasses]
  BaseLib|MdePkg/Library/BaseLib/BaseLib.inf
  BaseMemoryLib|MdePkg/Library/BaseMemoryLib/BaseMemoryLib.inf
  PrintLib|MdePkg/Library/BasePrintLib/BasePrintLib.inf
  DebugLib|MdePkg/Library/BaseDebugLibNull/BaseDebugLibNull.inf
  UefiLib|MdePkg/Library/UefiLib/UefiLib.inf
  UefiApplicationEntryPoint|MdePkg/Library/UefiApplicationEntryPoint/UefiApplicationEntryPoint.inf
  UefiBootServicesTableLib|MdePkg/Library/UefiBootServicesTableLib/UefiBootServicesTableLib.inf
  UefiRuntimeServicesTableLib|MdePkg/Library/UefiRuntimeServicesTableLib/UefiRuntimeServicesTableLib.inf
  DevicePathLib|MdePkg/Library/UefiDevicePathLib/UefiDevicePathLib.inf
  MemoryAllocationLib|MdePkg/Library/UefiMemoryAllocationLib/UefiMemoryAllocationLib.inf
  # Package-local freestanding libraries (workspace-relative paths).
  OpenMultiBootCoreLib|OpenMultiBootPkg/Library/OpenMultiBootCoreLib/OpenMultiBootCoreLib.inf
  OpenMultiBootPickerLib|OpenMultiBootPkg/Library/OpenMultiBootPickerLib/OpenMultiBootPickerLib.inf

[Components]
  OpenMultiBootPkg/Application/OpenMultiBootApp/OpenMultiBootApp.inf

# Note: the picker and core library TUs compile -mgeneral-regs-only via
# their own INF BuildOptions (freestanding C11: zero FP/SIMD, zero heap).
