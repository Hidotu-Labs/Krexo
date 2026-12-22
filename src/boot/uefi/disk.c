#include <Uefi.h>
#include <stdint.h>
#include <Guid/FileInfo.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>

extern EFI_BOOT_SERVICES *gBS;
static EFI_FILE_PROTOCOL *gRoot = NULL;

EFI_STATUS uefi_disk_init(EFI_HANDLE image_handle) {
  EFI_GUID loaded_image_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
  EFI_LOADED_IMAGE_PROTOCOL *image;
  EFI_STATUS status = gBS->HandleProtocol(image_handle, &loaded_image_guid,
                                          (void **)&image);
  if (EFI_ERROR(status))
    return status;
  if (!image->DeviceHandle)
    return EFI_NO_MEDIA;

  EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;
  status = gBS->HandleProtocol(image->DeviceHandle, &fs_guid, (void **)&fs);
  if (EFI_ERROR(status))
    return status;
  return fs->OpenVolume(fs, &gRoot);
}

EFI_STATUS uefi_read_file(const char *filename, UINTN limit, void **buffer,
                          UINTN *size) {
  if (!gRoot)
    return EFI_NOT_READY;

  CHAR16 name16[256];
  UINTN i = 0;
  for (; i < 255 && filename[i]; i++)
    name16[i] = (CHAR16)filename[i];
  name16[i] = 0;

  EFI_FILE_PROTOCOL *file = NULL;
  EFI_STATUS status = gRoot->Open(gRoot, &file, name16, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR(status))
    return status;

  EFI_GUID info_guid = EFI_FILE_INFO_ID;
  struct {
    EFI_FILE_INFO info;
    CHAR16 extra_name[255];
  } info;
  UINTN info_size = sizeof(info);
  status = file->GetInfo(file, &info_guid, &info_size, &info);
  if (EFI_ERROR(status))
    goto close;
  if ((info.info.Attribute & EFI_FILE_DIRECTORY) || info.info.FileSize > limit) {
    status = EFI_BAD_BUFFER_SIZE;
    goto close;
  }

  *size = (UINTN)info.info.FileSize;
  // File buffers are staging data, reclaimable after the kernel handoff.
  status = gBS->AllocatePool(EfiBootServicesData, *size + 1, buffer);
  if (EFI_ERROR(status))
    goto close;

  UINTN read_size = *size;
  status = file->Read(file, &read_size, *buffer);
  if (!EFI_ERROR(status) && read_size != *size)
    status = EFI_DEVICE_ERROR;
  if (EFI_ERROR(status))
    gBS->FreePool(*buffer);
  else
    ((uint8_t *)*buffer)[*size] = 0;

close:
  file->Close(file);
  return status;
}
