#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>
#include <common/fb.h>
#include <common/kprint.h>

// Global Boot Services pointer (set by uefi_init_debug)
extern EFI_BOOT_SERVICES *gBS;
extern EFI_HANDLE gImageHandle;

// Global GOP protocol pointer
static EFI_GRAPHICS_OUTPUT_PROTOCOL *gGop = NULL;

// Define GOP GUID (from MdePkg.dec)
EFI_GUID gEfiGraphicsOutputProtocolGuid = 
  { 0x9042A9DE, 0x23DC, 0x4A38, { 0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A }};

// Convert EFI pixel format to Krexo format
static krexo_fb_format_t efi_to_krexo_format(EFI_GRAPHICS_PIXEL_FORMAT efi_fmt) {
  switch (efi_fmt) {
    case PixelRedGreenBlueReserved8BitPerColor:
      return KREXO_FB_FORMAT_RGBX_8888;
    case PixelBlueGreenRedReserved8BitPerColor:
      return KREXO_FB_FORMAT_BGRX_8888;
    case PixelBitMask:
    case PixelBltOnly:
    default:
      return KREXO_FB_FORMAT_INVALID;
  }
}

int krexo_fb_init(krexo_fb_t *fb) {
  EFI_STATUS status;
  EFI_HANDLE *handles = NULL;
  UINTN num_handles = 0;

  // Locate GOP handles
  status = gBS->LocateHandleBuffer(
      ByProtocol,
      &gEfiGraphicsOutputProtocolGuid,
      NULL,
      &num_handles,
      &handles);

  if (EFI_ERROR(status) || num_handles == 0) {
    kprintf("GOP: No graphics output protocol found\n");
    return -1;
  }

  // Open GOP protocol on first handle
  status = gBS->OpenProtocol(
      handles[0],
      &gEfiGraphicsOutputProtocolGuid,
      (void **)&gGop,
      gImageHandle,
      NULL,
      EFI_OPEN_PROTOCOL_GET_PROTOCOL);

  gBS->FreePool(handles);

  if (EFI_ERROR(status)) {
    kprintf("GOP: Failed to open graphics protocol\n");
    return -1;
  }

  // Keep the active linear mode when the preferred resolution is unavailable.
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *mode = gGop->Mode;
  if (!mode || !mode->Info)
    return -1;

  UINT32 preferred_mode = mode->Mode;
  int current_supported =
      efi_to_krexo_format(mode->Info->PixelFormat) != KREXO_FB_FORMAT_INVALID;
  if (!current_supported || mode->Info->HorizontalResolution != 1024 ||
      mode->Info->VerticalResolution != 768) {
    int found_fallback = current_supported;
    for (UINT32 i = 0; i < mode->MaxMode; i++) {
      if (i == mode->Mode)
        continue;
      EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info;
      UINTN info_size;
      status = gGop->QueryMode(gGop, i, &info_size, &info);
      if (EFI_ERROR(status))
        continue;

      int supported = efi_to_krexo_format(info->PixelFormat) != KREXO_FB_FORMAT_INVALID;
      int preferred = supported && info->HorizontalResolution == 1024 &&
                      info->VerticalResolution == 768;
      gBS->FreePool(info);
      if (preferred) {
        preferred_mode = i;
        break;
      }
      if (supported && !found_fallback) {
        preferred_mode = i;
        found_fallback = 1;
      }
    }
  }

  if (preferred_mode != mode->Mode) {
    status = gGop->SetMode(gGop, preferred_mode);
    if (EFI_ERROR(status))
      kprintf("GOP: Failed to set mode %d\n", preferred_mode);
    mode = gGop->Mode;
  }

  krexo_fb_format_t format = efi_to_krexo_format(mode->Info->PixelFormat);
  if (format == KREXO_FB_FORMAT_INVALID || !mode->FrameBufferBase)
    return -1;

  fb->base = mode->FrameBufferBase;
  fb->size = mode->FrameBufferSize;
  fb->width = mode->Info->HorizontalResolution;
  fb->height = mode->Info->VerticalResolution;
  fb->pitch = mode->Info->PixelsPerScanLine * 4;
  fb->bpp = 32;
  fb->format = format;

  return 0;
}
