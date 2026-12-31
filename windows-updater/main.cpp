#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <bcrypt.h>
#include <cfgmgr32.h>
#include <commctrl.h>
#include <commdlg.h>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <devguid.h>
#include <memory>
#include <ntddscsi.h>
#include <setupapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <winhttp.h>
#include <winioctl.h>
#pragma comment(lib, "setupapi")
using namespace std;
struct Error : runtime_error {
  using runtime_error::runtime_error;
};
struct Handle {
  HANDLE h = INVALID_HANDLE_VALUE;
  Handle() = default;
  explicit Handle(HANDLE x) : h(x) {}
  ~Handle() {
    if (h != INVALID_HANDLE_VALUE && h)
      CloseHandle(h);
  }
  Handle(const Handle &) = delete;
  Handle &operator=(const Handle &) = delete;
  Handle(Handle &&x) noexcept : h(x.h) { x.h = INVALID_HANDLE_VALUE; }
  Handle &operator=(Handle &&x) noexcept {
    if (this != &x) {
      if (h != INVALID_HANDLE_VALUE && h)
        CloseHandle(h);
      h = x.h;
      x.h = INVALID_HANDLE_VALUE;
    }
    return *this;
  }
  operator HANDLE() const { return h; }
  bool ok() const { return h != INVALID_HANDLE_VALUE && h; }
};
static wstring widen(const string &s) { return wstring(s.begin(), s.end()); }
static string narrow(const wstring &s) { return string(s.begin(), s.end()); }
static string winerr(const char *s) {
  return string(s) + " (Windows error " + to_string(GetLastError()) + ")";
}
static void check(bool ok, const char *msg) {
  if (!ok)
    throw Error(winerr(msg));
}
static constexpr size_t PART1_MAX_BYTES = 137086ULL * 512ULL;
static vector<unsigned char> readfile(const wstring &p,
                                      size_t limit = PART1_MAX_BYTES) {
  Handle f(CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                       OPEN_EXISTING, 0, nullptr));
  check(f.ok(), "Cannot open file");
  LARGE_INTEGER n;
  check(GetFileSizeEx(f, &n) && n.QuadPart >= 0 &&
            (uint64_t)n.QuadPart <= limit,
        "Invalid file size");
  vector<unsigned char> b((size_t)n.QuadPart);
  DWORD got = 0;
  check(ReadFile(f, b.data(), (DWORD)b.size(), &got, nullptr) &&
            got == b.size(),
        "Cannot read file");
  return b;
}
static void writefile(const wstring &p, const vector<unsigned char> &b) {
  Handle f(CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, nullptr));
  check(f.ok(), "Cannot create file");
  DWORD n = 0;
  check(WriteFile(f, b.data(), (DWORD)b.size(), &n, nullptr) && n == b.size(),
        "Cannot write file");
  check(FlushFileBuffers(f), "Cannot flush file");
}
static string sha256(const vector<unsigned char> &b) {
  BCRYPT_ALG_HANDLE a = nullptr;
  BCRYPT_HASH_HANDLE h = nullptr;
  DWORD n = 0, objn = 0;
  vector<unsigned char> out(32);
  if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
    throw Error("SHA-256 unavailable");
  if (BCryptGetProperty(a, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objn, sizeof(objn),
                        &n, 0) < 0) {
    BCryptCloseAlgorithmProvider(a, 0);
    throw Error("SHA-256 setup failed");
  }
  vector<unsigned char> obj(objn);
  bool ok = BCryptCreateHash(a, &h, obj.data(), objn, nullptr, 0, 0) >= 0 &&
            BCryptHashData(h, (PUCHAR)b.data(), (ULONG)b.size(), 0) >= 0 &&
            BCryptFinishHash(h, out.data(), 32, 0) >= 0;
  if (h)
    BCryptDestroyHash(h);
  BCryptCloseAlgorithmProvider(a, 0);
  if (!ok)
    throw Error("SHA-256 failed");
  char hex[65];
  for (int i = 0; i < 32; i++)
    sprintf(hex + i * 2, "%02x", out[i]);
  return hex;
}
struct Firmware {
  const char *selector; // CLI --version value, e.g. "ls100-1.40"
  const char *version;  // expected installed version, e.g. "1.40"
  const char *label;    // GUI selector text
  size_t size;
  const char *digest;
  size_t installer_size;
  const char *installer_digest;
  // Device profile (DM-5 default; LS-100 added 2026-12-29, untested on
  // Windows -- see docs). device_id is the E0 0B model ID. Custom images
  // carry an explicit target model: the recorder must match device_id and
  // the image must fit that model's part1_max before staging.
  int device_id = 21;
  const char *stage_name = "t2020_firm.bin";
  size_t part1_max = 137086ULL * 512ULL;
  bool nested_installer = true;  // LS-100: firmware is BIN/251 directly
};
static const Firmware FW[] = {
    {"1.51", "1.51", "DM-5 1.51 (download automatically)", 14619660,
     "d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b",
     59408384,
     "222b4850c5c39f50f2e3c6dc198306b47ec246540efbbbefaf978e5fa8198212"},
    {"1.30", "1.30", "DM-5 1.30 (local file or cache)", 14242828,
     "1a47a53e0913efe23b78a89a48d5458b2b98b2b1455f266c55449b5c786410e9",
     49221632,
     "4104d0e736eab8a80bbe2e3ca867aff9e59de1d7d7b361a7642b182b0cc7cd8c"},
    {"ls100-1.40", "1.40", "LS-100 1.40 (download automatically)", 16438284,
     "8be8db7e95d83dd65db5b75323a2a1165bfe4de945bfc69aa646fecd1700baa3",
     17559552,
     "4f16993cdf6308341e77c362a35b643ca4a479ab36c3ad5018cb2b2ef1c266a3",
     29, "t4018_firm.bin", 130945ULL * 512ULL, false},
    {"custom", "custom", "Custom image for DM-5 (advanced)", 0, "", 0, "",
     21, "t2020_firm.bin", 137086ULL * 512ULL, false},
    {"custom", "custom", "Custom image for LS-100 (advanced)", 0, "", 0, "",
     29, "t4018_firm.bin", 130945ULL * 512ULL, false}};
static bool is_custom_firmware(const Firmware &f) {
  return string(f.selector) == "custom";
}
static const char *model_name(int device_id) {
  if (device_id == 21)
    return "Olympus DM-5";
  if (device_id == 29)
    return "Olympus LS-100";
  return "Olympus recorder";
}
static const Firmware &custom_firmware_for(int device_id) {
  for (const auto &f : FW)
    if (is_custom_firmware(f) && f.device_id == device_id)
      return f;
  throw Error("No custom-image profile for the target model");
}
static void validate_custom_firmware(const vector<unsigned char> &b,
                                     size_t cap = PART1_MAX_BYTES) {
  if (b.size() <= 0x1004 || b.size() > cap)
    throw Error("Custom firmware size exceeds Partition 1 capacity");
  if (b[3] != 0xEB)
    throw Error("Custom firmware failed sanity check: missing ARM Stage-1 "
                "branch at offset 0x0");
  if (b[0x1000] != 0x18 || b[0x1001] != 0xF0 || b[0x1002] != 0x9F ||
      b[0x1003] != 0xE5)
    throw Error("Custom firmware failed sanity check: missing ARM SDRAM reset "
                "vector at offset 0x1000");
}
static bool valid(const vector<unsigned char> &b, size_t size,
                  const char *digest) {
  return b.size() == size && sha256(b) == digest;
}
// A custom profile must not become a way to stage the other model's known
// stock image: check the loaded bytes against every stock profile and
// reject a conflicting model before staging.
static void reject_conflicting_stock(const vector<unsigned char> &b,
                                     int target_device_id,
                                     const Firmware *profiles,
                                     size_t count) {
  for (size_t i = 0; i < count; i++) {
    const Firmware &f = profiles[i];
    if (is_custom_firmware(f) || f.device_id == target_device_id)
      continue;
    if (valid(b, f.size, f.digest) ||
        valid(b, f.installer_size, f.installer_digest))
      throw Error(string("Firmware is the known stock image for the ") +
                  model_name(f.device_id) +
                  " but the custom target model is the " +
                  model_name(target_device_id) + "; refusing to stage");
  }
}
static void reject_conflicting_stock(const vector<unsigned char> &b,
                                     int target_device_id) {
  reject_conflicting_stock(b, target_device_id, FW, std::size(FW));
}
static wstring tempname() {
  wchar_t dir[MAX_PATH], p[MAX_PATH];
  check(GetTempPathW(MAX_PATH, dir) > 0 && GetTempFileNameW(dir, L"dm5", 0, p),
        "Cannot create temporary file");
  return p;
}
struct Temp {
  wstring p = tempname();
  ~Temp() { DeleteFileW(p.c_str()); }
};
static vector<unsigned char> resource(const wstring &p, int id) {
  HMODULE m =
      LoadLibraryExW(p.c_str(), nullptr,
                     LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
  check(m != nullptr, "Cannot inspect installer resources");
  HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(id), L"BIN");
  if (!r) {
    FreeLibrary(m);
    throw Error("Installer resource missing");
  }
  DWORD n = SizeofResource(m, r);
  HGLOBAL h = LoadResource(m, r);
  auto data = (unsigned char *)LockResource(h);
  if (!data || !n) {
    FreeLibrary(m);
    throw Error("Cannot read installer resource");
  }
  vector<unsigned char> b(data, data + n);
  FreeLibrary(m);
  return b;
}
static vector<unsigned char> extract(const vector<unsigned char> &source,
                                     const Firmware &f) {
  if (valid(source, f.size, f.digest))
    return source;
  if (!valid(source, f.installer_size, f.installer_digest))
    throw Error(
        "File does not match the selected firmware or its original installer");
  Temp outer, inner;
  writefile(outer.p, source);
  if (!f.nested_installer) {
    auto image = resource(outer.p, 251);
    if (!valid(image, f.size, f.digest))
      throw Error("Extracted firmware failed SHA-256 verification");
    return image;
  }
  auto stage = resource(outer.p, 148);
  writefile(inner.p, stage);
  auto image = resource(inner.p, 251);
  if (!valid(image, f.size, f.digest))
    throw Error("Extracted firmware failed SHA-256 verification");
  return image;
}
struct DownloadSource {
  const char *host;
  const char *path;
};
// Stock installers fetched automatically when no local file is selected.
// The downloaded bytes are still verified against the profile's installer
// and firmware SHA-256 hashes in extract() before anything is staged.
static const DownloadSource *download_source(const Firmware &f) {
  static const DownloadSource dm5_151{
      "web.archive.org",
      "/web/20210323204504id_/https://cs.olympus-imaging.jp/"
      "en/support/imsg/npls/download/software/dm5/files/"
      "DM4_5_FWUPDATE_V151.exe"};
  // Olympus no longer offers the LS-100 1.40 installer; preserved copy:
  // https://archive.org/details/olympus-ls-100-firmware-v140
  static const DownloadSource ls100_140{
      "archive.org",
      "/download/olympus-ls-100-firmware-v140/LS100_FWUPDATE_V140.exe"};
  if (string(f.selector) == "1.51")
    return &dm5_151;
  if (string(f.selector) == "ls100-1.40")
    return &ls100_140;
  return nullptr;
}
static vector<unsigned char> download(const Firmware &f) {
  const DownloadSource *source = download_source(f);
  if (!source)
    throw Error(string("Select a local installer or firmware image for ") +
                f.label);
  HINTERNET s =
      WinHttpOpen(L"DM5 Updater/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!s)
    throw Error("Cannot initialize download");
  wstring host = widen(source->host), path = widen(source->path);
  HINTERNET c =
      WinHttpConnect(s, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
  HINTERNET r = c ? WinHttpOpenRequest(
                        c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                  : nullptr;
  vector<unsigned char> b;
  bool ok = r &&
            WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(r, nullptr);
  DWORD status = 0, sz = sizeof(status);
  if (ok)
    ok = WinHttpQueryHeaders(
             r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
             WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz,
             WINHTTP_NO_HEADER_INDEX) &&
         status == 200;
  while (ok) {
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(r, &available)) {
      ok = false;
      break;
    }
    if (!available)
      break;
    if (b.size() + available > f.installer_size) {
      ok = false;
      break;
    }
    size_t old = b.size();
    b.resize(old + available);
    DWORD got = 0;
    if (!WinHttpReadData(r, b.data() + old, available, &got)) {
      ok = false;
      break;
    }
    b.resize(old + got);
    if (!got) {
      ok = false;
      break;
    }
  }
  if (r)
    WinHttpCloseHandle(r);
  if (c)
    WinHttpCloseHandle(c);
  WinHttpCloseHandle(s);
  if (!ok)
    throw Error(
        "Download failed or Internet Archive returned an unexpected response");
  return b;
}
static wstring cachepath(const Firmware &f) {
  PWSTR p = nullptr;
  check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)),
        "Cannot find local application data");
  wstring d = p;
  CoTaskMemFree(p);
  d += L"\\DM5Updater";
  if (!CreateDirectoryW(d.c_str(), nullptr) &&
      GetLastError() != ERROR_ALREADY_EXISTS)
    throw Error(winerr("Cannot create cache"));
  return d + L"\\firmware-" + widen(f.selector) + L".bin";
}
static vector<unsigned char> firmware(const Firmware &f,
                                      const wstring &source) {
  if (is_custom_firmware(f)) {
    if (source.empty())
      throw Error("Select a custom firmware .bin image");
    auto b = readfile(source, f.part1_max);
    validate_custom_firmware(b, f.part1_max);
    reject_conflicting_stock(b, f.device_id);
    return b;
  }
  wstring p = cachepath(f);
  if (source.empty()) {
    try {
      auto b = readfile(p);
      if (valid(b, f.size, f.digest))
        return b;
    } catch (...) {
    }
    if (!download_source(f))
      throw Error(string("Select a local installer or firmware image for ") +
                  f.label);
  }
  auto b = extract(source.empty() ? download(f) : readfile(source), f);
  wstring tmp = p + L".tmp";
  writefile(tmp, b);
  check(MoveFileExW(tmp.c_str(), p.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
        "Cannot save firmware cache");
  return b;
}
struct Volume {
  wstring root, usb;
  DWORD disk;
  long long start;
  DWORD block;
  string firmware_version;
  int device_id = 21;
};
static wstring upper(wstring s) {
  transform(s.begin(), s.end(), s.begin(),
            [](wchar_t c) { return (wchar_t)towupper(c); });
  return s;
}
struct RecorderDisk {
  DWORD number;
  wstring usb;
  wstring instance;
};
static vector<RecorderDisk> recorder_disks() {
  vector<RecorderDisk> disks;
  HDEVINFO info =
      SetupDiGetClassDevsW(&GUID_DEVINTERFACE_DISK, nullptr, nullptr,
                           DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
  if (info == INVALID_HANDLE_VALUE)
    return disks;
  for (DWORD i = 0;; i++) {
    SP_DEVICE_INTERFACE_DATA di = {sizeof(di)};
    if (!SetupDiEnumDeviceInterfaces(info, nullptr, &GUID_DEVINTERFACE_DISK, i,
                                     &di))
      break;
    DWORD need = 0;
    SetupDiGetDeviceInterfaceDetailW(info, &di, nullptr, 0, &need, nullptr);
    if (need < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
      continue;
    vector<BYTE> mem(need);
    auto detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)mem.data();
    detail->cbSize = sizeof(*detail);
    SP_DEVINFO_DATA dev = {sizeof(dev)};
    if (!SetupDiGetDeviceInterfaceDetailW(info, &di, detail, need, nullptr,
                                          &dev))
      continue;
    Handle h(CreateFileW(detail->DevicePath, 0,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_EXISTING, 0, nullptr));
    STORAGE_DEVICE_NUMBER dn = {};
    DWORD got = 0;
    if (!h.ok() ||
        !DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &dn,
                         sizeof(dn), &got, nullptr))
      continue;
    wchar_t instance[1024];
    if (CM_Get_Device_IDW(dev.DevInst, instance, 1024, 0) != CR_SUCCESS)
      continue;
    DEVINST node = dev.DevInst;
    for (int depth = 0; depth < 12; depth++) {
      wchar_t id[1024];
      if (CM_Get_Device_IDW(node, id, 1024, 0) == CR_SUCCESS) {
        wstring u = upper(id);
        // Any Olympus VID; DM-5 PIDs 0240/0241, LS-100 PID unknown.
        // E0 0B DeviceID in identify() is the real gate.
        if (u.find(L"USB\\VID_07B4&") != wstring::npos) {
          disks.push_back({dn.DeviceNumber, u, upper(instance)});
          break;
        }
      }
      DEVINST parent;
      if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS)
        break;
      node = parent;
    }
  }
  SetupDiDestroyDeviceInfoList(info);
  return disks;
}
static wstring usb_for_disk(DWORD disk) {
  for (const auto &candidate : recorder_disks())
    if (candidate.number == disk)
      return candidate.usb;
  return {};
}
static bool same_recorder_disk(const RecorderDisk &before,
                               const RecorderDisk &after) {
  // The storage instance identifies the recorder and LUN. Windows may assign
  // a different physical disk number or USB product ID after re-enumeration.
  return !before.instance.empty() && before.instance == after.instance;
}
static vector<Volume> volumes() {
  vector<Volume> out;
  DWORD mask = GetLogicalDrives();
  for (int i = 0; i < 26; i++) {
    if (!(mask & (1u << i)))
      continue;
    wstring root;
    root += (wchar_t)(L'A' + i);
    root += L":\\";
    wchar_t fs[32] = {};
    if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr,
                               nullptr, fs, 32))
      continue;
    wstring type = upper(fs);
    if (type != L"FAT" && type != L"FAT32")
      continue;
    wstring name = L"\\\\.\\" + root.substr(0, 2);
    Handle h(CreateFileW(name.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_EXISTING, 0, nullptr));
    if (!h.ok())
      continue;
    VOLUME_DISK_EXTENTS ext = {};
    DWORD got = 0;
    if (!DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0,
                         &ext, sizeof(ext), &got, nullptr) ||
        ext.NumberOfDiskExtents != 1)
      continue;
    auto d = ext.Extents[0].DiskNumber;
    wstring usb = usb_for_disk(d);
    if (usb.empty())
      continue;
    wstring disk = L"\\\\.\\PhysicalDrive" + to_wstring(d);
    Handle dh(CreateFileW(disk.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          nullptr, OPEN_EXISTING, 0, nullptr));
    DISK_GEOMETRY geo = {};
    if (!dh.ok() ||
        !DeviceIoControl(dh, IOCTL_DISK_GET_DRIVE_GEOMETRY, nullptr, 0, &geo,
                         sizeof(geo), &got, nullptr) ||
        !geo.BytesPerSector)
      continue;
    out.push_back({root, usb, d, ext.Extents[0].StartingOffset.QuadPart,
                   geo.BytesPerSector});
  }
  sort(out.begin(), out.end(),
       [](const Volume &a, const Volume &b) { return a.start < b.start; });
  return out;
}
struct Packet {
  SCSI_PASS_THROUGH s;
  ULONG pad;
  UCHAR sense[64];
  UCHAR data[65536];
};
struct Reply {
  bool io;
  DWORD error;
  UCHAR status;
  vector<unsigned char> data, sense;
};
static Reply scsi(HANDLE h, vector<unsigned char> cdb, DWORD length,
                  DWORD timeout = 2) {
  if (length > 65536)
    throw Error("Unsupported block size");
  Packet p = {};
  p.s.Length = sizeof(SCSI_PASS_THROUGH);
  p.s.CdbLength = (UCHAR)cdb.size();
  p.s.SenseInfoLength = sizeof(p.sense);
  p.s.DataIn = length ? SCSI_IOCTL_DATA_IN : SCSI_IOCTL_DATA_UNSPECIFIED;
  p.s.DataTransferLength = length;
  p.s.TimeOutValue = timeout;
  p.s.DataBufferOffset = offsetof(Packet, data);
  p.s.SenseInfoOffset = offsetof(Packet, sense);
  copy(cdb.begin(), cdb.end(), p.s.Cdb);
  DWORD got = 0;
  bool ok = DeviceIoControl(h, IOCTL_SCSI_PASS_THROUGH, &p, sizeof(p), &p,
                            sizeof(p), &got, nullptr);
  DWORD e = ok ? 0 : GetLastError();
  DWORD n = min<DWORD>(p.s.DataTransferLength, length);
  return {ok, e, p.s.ScsiStatus, vector<unsigned char>(p.data, p.data + n),
          vector<unsigned char>(p.sense, p.sense + sizeof(p.sense))};
}
static Reply good(HANDLE h, vector<unsigned char> c, DWORD size,
                  size_t minimum = 0) {
  auto r = scsi(h, c, size);
  if (!r.io || r.status || r.data.size() < minimum)
    throw Error("SCSI command failed, rejected, or returned a short response");
  return r;
}
static int sensekey(const Reply &r) {
  if (!r.io || r.status != 2 || r.sense.size() < 14)
    return -1;
  int code = r.sense[0] & 127;
  if (code == 0x70 && r.sense[7] >= 6)
    return r.sense[2] & 15;
  if (code == 0x72)
    return r.sense[1] & 15;
  return -1;
}
static bool invalid_field(const Reply &r) {
  int code = r.sense[0] & 127;
  return sensekey(r) == 5 &&
         ((code == 0x70 && r.sense[12] == 0x24 && r.sense[13] == 0) ||
          (code == 0x72 && r.sense[2] == 0x24 && r.sense[3] == 0));
}
static Handle diskhandle(DWORD d) {
  wstring p = L"\\\\.\\PhysicalDrive" + to_wstring(d);
  Handle h(CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                       OPEN_EXISTING, 0, nullptr));
  check(h.ok(), "Cannot open recorder disk (administrator access required)");
  return h;
}
static int identify(HANDLE h) {
  auto a = good(h, {0x12, 0, 0, 0, 0xff, 0}, 256, 15);
  if (string(a.data.begin() + 8, a.data.begin() + 15) != "OLYMPUS")
    throw Error("Unexpected SCSI vendor");
  auto b = good(h, {0xe0, 0x0b, 0, 4, 0, 0}, 256, 4);
  uint32_t id = (uint32_t(b.data[0]) << 24) | (uint32_t(b.data[1]) << 16) |
                (uint32_t(b.data[2]) << 8) | uint32_t(b.data[3]);
  if (id != 21 && id != 29)
    throw Error("Device is not a DM-5 or LS-100");
  return (int)id;
}
static string parse_firmware_version(const vector<unsigned char> &data) {
  const string text(data.begin(), data.end());
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  size_t marker = text.find("Ver ");
  if (marker == string::npos)
    return {};
  const size_t start = marker + 4;
  size_t end = start;
  while (end < text.size() && digit(text[end]))
    ++end;
  if (end == start || end == text.size() || text[end] != '.')
    return {};
  const size_t fraction = ++end;
  while (end < text.size() && digit(text[end]))
    ++end;
  if (end == fraction)
    return {};
  // The recorder can report versions such as 1.510 for a release named 1.51.
  while (end - fraction > 2 && text[end - 1] == '0')
    --end;
  return text.substr(start, end - start);
}
static string recorder_version(HANDLE recorder) {
  return parse_firmware_version(
      good(recorder, {0xe0, 2, 0, 0x12, 0, 0}, 256, 18).data);
}
static vector<Volume> discover(bool read_version = false) {
  auto all = volumes();
  vector<Volume> valid;
  for (auto &v : all)
    try {
      auto h = diskhandle(v.disk);
      v.device_id = identify(h);
      if (read_version) {
        try {
          v.firmware_version = recorder_version(h);
        } catch (const Error &) {
          // A failed version query does not invalidate the recorder identity.
        }
      }
      valid.push_back(v);
    } catch (...) {
    }
  return valid;
}
static vector<unsigned char> readcdb(const Volume &v) {
  if (v.start < 0 || v.start % v.block)
    throw Error("Invalid partition offset");
  uint64_t lba = (uint64_t)v.start / v.block;
  if (lba <= 0xffffffff) {
    return {0x28,
            8,
            (unsigned char)(lba >> 24),
            (unsigned char)(lba >> 16),
            (unsigned char)(lba >> 8),
            (unsigned char)lba,
            0,
            0,
            1,
            0};
  }
  vector<unsigned char> c(16);
  c[0] = 0x88;
  c[1] = 8;
  for (int i = 0; i < 8; i++)
    c[2 + i] = (unsigned char)(lba >> (56 - 8 * i));
  c[13] = 1;
  return c;
}
static HWND window, versionBox, deviceBox, statusBox, sourceBox, updateButton,
    refreshButton, browseButton;
static vector<Volume> devices;
static wstring selectedSource;
static bool cliMode = false;
static const UINT WM_STATUS = WM_APP + 1, WM_DONE = WM_APP + 2;
static void write_console_line(DWORD std_handle_id, const string &s) {
  HANDLE h = GetStdHandle(std_handle_id);
  if (h == INVALID_HANDLE_VALUE || !h)
    return;
  string line = s + "\r\n";
  DWORD written = 0;
  WriteFile(h, line.data(), (DWORD)line.size(), &written, nullptr);
}
static void status(const wstring &s) {
  if (cliMode) {
    write_console_line(STD_ERROR_HANDLE, "[dm5-updater] " + narrow(s));
    return;
  }
  if (window)
    PostMessageW(window, WM_STATUS, 0, (LPARAM) new wstring(s));
}
static void stage(const Volume &v, const vector<unsigned char> &b,
                  const char *stage_name = "t2020_firm.bin") {
  wstring a = v.root + L"System", d = a + L"\\Update";
  if (!CreateDirectoryW(a.c_str(), nullptr) &&
      GetLastError() != ERROR_ALREADY_EXISTS)
    throw Error(winerr("Cannot create System directory"));
  if (!CreateDirectoryW(d.c_str(), nullptr) &&
      GetLastError() != ERROR_ALREADY_EXISTS)
    throw Error(winerr("Cannot create Update directory"));
  for (const auto &dir : {a, d}) {
    DWORD attrs = GetFileAttributesW(dir.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
      throw Error("Recorder update directory is invalid or a reparse point");
  }
  wstring tmp = d + L"\\dm5-updater.tmp", dest = d + L"\\" + widen(stage_name);
  writefile(tmp, b);
  if (sha256(readfile(tmp)) != sha256(b)) {
    DeleteFileW(tmp.c_str());
    throw Error("Firmware copy verification failed");
  }
  check(MoveFileExW(tmp.c_str(), dest.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
        "Cannot publish firmware");
}
static vector<Handle> lock_recorder_volumes(const wstring &usb) {
  vector<Handle> locks;
  wchar_t name[MAX_PATH];
  HANDLE enumeration = FindFirstVolumeW(name, MAX_PATH);
  check(enumeration != INVALID_HANDLE_VALUE, "Cannot enumerate volumes");
  try {
    do {
      wstring path = name;
      if (!path.empty() && path.back() == L'\\')
        path.pop_back();
      Handle volume(CreateFileW(path.c_str(), 0,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr));
      if (!volume.ok())
        continue;
      VOLUME_DISK_EXTENTS ext = {};
      DWORD n = 0;
      if (!DeviceIoControl(volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                           nullptr, 0, &ext, sizeof(ext), &n, nullptr))
        continue;
      if (ext.NumberOfDiskExtents != 1 ||
          usb_for_disk(ext.Extents[0].DiskNumber) != usb)
        continue;
      volume = Handle(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, 0, nullptr));
      check(volume.ok(), "Cannot open recorder volume for dismount");
      check(FlushFileBuffers(volume), "Cannot flush recorder volume");
      check(
          DeviceIoControl(volume, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &n,
                          nullptr),
          "Cannot lock recorder volume; close files and applications using it");
      check(DeviceIoControl(volume, FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr,
                            0, &n, nullptr),
            "Cannot dismount recorder volume");
      locks.push_back(move(volume));
    } while (FindNextVolumeW(enumeration, name, MAX_PATH));
    if (GetLastError() != ERROR_NO_MORE_FILES)
      throw Error(winerr("Cannot enumerate recorder volumes"));
    FindVolumeClose(enumeration);
  } catch (...) {
    FindVolumeClose(enumeration);
    throw;
  }
  if (locks.empty())
    throw Error("Recorder volume disappeared before dismount");
  return locks;
}
static string update(Volume v, Firmware f, wstring source) {
  Handle mutex(CreateMutexW(nullptr, FALSE, L"Global\\DM5FirmwareUpdater"));
  check(mutex.ok(), "Cannot create updater lock");
  DWORD wait = WaitForSingleObject(mutex, 0);
  if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
    throw Error("Another DM-5 update is already running");
  status(L"Preparing and verifying firmware...");
  auto image = firmware(f, source);
  status(L"Checking recorder...");
  auto found_before = discover();
  bool matches = false;
  for (const auto &x : found_before)
    if (x.usb == v.usb && x.disk == v.disk && x.root == v.root &&
        x.start == v.start)
      matches = true;
  if (!matches)
    throw Error(
        "Selected recorder changed or disappeared. Refresh and try again.");
  auto h = diskhandle(v.disk);
  int recorder_id = identify(h);
  if (recorder_id != f.device_id)
    throw Error("Firmware/recorder device mismatch; refusing to stage");
  wstring disk_instance;
  for (const auto &disk : recorder_disks())
    if (disk.number == v.disk && disk.usb == v.usb)
      disk_instance = disk.instance;
  if (disk_instance.empty())
    throw Error("Cannot identify the recorder's storage instance");
  const RecorderDisk selected_disk{v.disk, v.usb, disk_instance};
  good(h, {0xe0, 2, 0, 0x12, 0, 0}, 256, 18);
  good(h, {0xe0, 0, 0, 8, 0, 0}, 256, 8);
  auto pre = good(h, {0xe0, 1, 8, 0, 0, 0}, 256, 3);
  if (pre.data[2] == 3)
    good(h, {0xe2, 2, 0, 0, 0, 0}, 0);
  status(L"Copying and verifying firmware on the recorder...");
  stage(v, image, f.stage_name);
  auto c = readcdb(v);
  auto base = scsi(h, c, v.block);
  if (invalid_field(base)) {
    c[1] = 0;
    base = scsi(h, c, v.block);
  }
  if (!base.io || base.status || base.data.size() != v.block)
    throw Error("Baseline disk read failed");
  auto locks = lock_recorder_volumes(v.usb);
  Sleep(2400);
  status(L"Preparing recorder for firmware update...");
  good(h, {0xe4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 256);
  bool ready = false;
  for (int i = 0; i < 3; i++) {
    auto r = scsi(h, c, v.block);
    if (sensekey(r) == 2) {
      ready = true;
      break;
    }
    if (!r.io || r.status || r.data.size() != v.block)
      throw Error("Ambiguous recorder readiness after preparation");
  }
  if (!ready)
    throw Error("Recorder volume remained readable after preparation");
  Sleep(2000);
  status(L"Starting firmware update. Do not disconnect the recorder...");
  auto result = scsi(h, {0xe4, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 0, 300);
  if (!result.io)
    throw Error("Update command completion is uncertain. Check the recorder "
                "before trying again.");
  if (result.status)
    throw Error("Recorder rejected the update command. Check the recorder "
                "before trying again.");
  locks.clear();
  h = Handle();
  status(L"Waiting up to five minutes for the recorder to return...");
  ULONGLONG until = GetTickCount64() + 300000;
  while (GetTickCount64() < until) {
    Sleep(2000);
    const auto disks = recorder_disks();
    const auto found = find_if(disks.begin(), disks.end(), [&](const auto &disk) {
      return same_recorder_disk(selected_disk, disk);
    });
    if (found == disks.end())
      continue;
    string installed;
    try {
      auto nh = diskhandle(found->number);
      identify(nh);
      // The same block returned NOT READY after prepare. Require it to be
      // readable again, even if Windows never exposed a gap in enumeration.
      auto block = scsi(nh, c, v.block);
      if (!block.io || block.status || block.data.size() != v.block)
        continue;
      installed = recorder_version(nh);
    } catch (const Error &) {
      continue;
    }
    if (installed.empty())
      continue;
    if (!is_custom_firmware(f) && installed != f.version)
      throw Error("Recorder returned with firmware " + installed +
                  ". Check it before retrying.");
    return installed;
  }
  throw Error("Recorder did not return and report the selected version within "
              "five minutes. Check it before retrying.");
}
static void enable(bool yes) {
  EnableWindow(updateButton, yes);
  EnableWindow(refreshButton, yes);
  EnableWindow(browseButton, yes);
  EnableWindow(deviceBox, yes);
  EnableWindow(versionBox, yes);
  if (!yes) {
    SetFocus(statusBox);
  } else if (GetFocus() == statusBox) {
    SetFocus(updateButton);
  }
}
static LRESULT CALLBACK status_edit_proc(HWND edit, UINT message, WPARAM key,
                                         LPARAM detail, UINT_PTR, DWORD_PTR) {
  if (message == WM_GETDLGCODE) {
    LRESULT code = DefSubclassProc(edit, message, key, detail);
    // A multiline edit must give Tab to the dialog manager. Keep its native
    // behavior for selection, reading and all other edit keys.
    const auto *input = reinterpret_cast<const MSG *>(detail);
    if ((!input && key == 0) || key == VK_TAB ||
        (input && input->wParam == VK_TAB))
      return code & ~(DLGC_WANTTAB | DLGC_WANTMESSAGE);
    return code;
  }
  // Also handle Tab if it reaches the edit directly rather than the dialog.
  if (message == WM_KEYDOWN && key == VK_TAB) {
    HWND next = GetNextDlgTabItem(GetParent(edit), edit,
                                  (GetKeyState(VK_SHIFT) & 0x8000) != 0);
    if (next && next != edit)
      SetFocus(next);
    return 0;
  }
  if (message == WM_CHAR && key == L'\t')
    return 0;
  return DefSubclassProc(edit, message, key, detail);
}
static void refresh(bool show_status = true) {
  auto previous = SendMessageW(deviceBox, CB_GETCURSEL, 0, 0);
  wstring selected_usb;
  if (previous >= 0 && static_cast<size_t>(previous) < devices.size())
    selected_usb = devices[previous].usb;
  devices = discover(true);
  SendMessageW(deviceBox, CB_RESETCONTENT, 0, 0);
  vector<Volume> unique;
  for (auto &v : devices) {
    auto existing = find_if(unique.begin(), unique.end(), [&](const Volume &x) {
      return x.usb == v.usb;
    });
    if (existing == unique.end())
      unique.push_back(v);
    else if (existing->firmware_version.empty())
      existing->firmware_version = v.firmware_version;
  }
  devices = unique;
  size_t selection = 0;
  for (size_t i = 0; i < devices.size(); ++i) {
    const auto &v = devices[i];
    if (v.usb == selected_usb)
      selection = i;
    wstring text = widen(model_name(v.device_id)) + L" (" + v.root +
                   L") - firmware " +
                   (v.firmware_version.empty() ? L"unknown"
                                               : widen(v.firmware_version));
    SendMessageW(deviceBox, CB_ADDSTRING, 0, (LPARAM)text.c_str());
  }
  if (!devices.empty()) {
    SendMessageW(deviceBox, CB_SETCURSEL, selection, 0);
    if (show_status)
      SetWindowTextW(statusBox, L"Recorder found. Select a firmware version.");
  } else if (show_status)
    SetWindowTextW(
        statusBox,
        L"No recorder found. Connect it in USB storage mode and select "
        L"Refresh.");
}
static HWND control(const wchar_t *cls, const wchar_t *txt, DWORD style, int x,
                    int y, int w, int h, int id) {
  return CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                         window, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr),
                         nullptr);
}
static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
  case WM_CREATE: {
    window = hwnd;
    control(L"STATIC", L"Recorder:", 0, 20, 20, 160, 22, 0);
    deviceBox =
        control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL,
                20, 44, 450, 180, 101);
    refreshButton =
        control(L"BUTTON", L"&Refresh", WS_TABSTOP, 480, 43, 100, 27, 102);
    control(L"STATIC", L"Firmware version:", 0, 20, 82, 180, 22, 0);
    versionBox = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 20,
                         106, 300, 120, 103);
    // Populate from the profiles and bind each option to its profile
    // index, so adding a profile cannot shift a label onto another entry.
    for (int i = 0; i < (int)std::size(FW); i++) {
      wstring label = widen(FW[i].label);
      LRESULT item = SendMessageW(versionBox, CB_ADDSTRING, 0,
                                  (LPARAM)label.c_str());
      SendMessageW(versionBox, CB_SETITEMDATA, (WPARAM)item, (LPARAM)i);
    }
    SendMessageW(versionBox, CB_SETCURSEL, 0, 0);
    control(L"STATIC", L"Optional local installer or firmware:", 0, 20, 144,
            300, 22, 0);
    sourceBox = control(L"EDIT", L"",
                        WS_BORDER | ES_AUTOHSCROLL | ES_READONLY | WS_TABSTOP,
                        20, 168, 450, 25, 104);
    browseButton =
        control(L"BUTTON", L"&Browse...", WS_TABSTOP, 480, 167, 100, 27, 105);
    updateButton =
        control(L"BUTTON", L"&Update firmware", BS_DEFPUSHBUTTON | WS_TABSTOP,
                20, 210, 180, 32, 106);
    control(L"STATIC", L"Status:", 0, 20, 260, 100, 20, 0);
    statusBox = control(L"EDIT", L"",
                        WS_BORDER | ES_MULTILINE | ES_READONLY | WS_TABSTOP |
                            WS_VSCROLL | ES_AUTOVSCROLL,
                        20, 284, 560, 100, 107);
    if (!statusBox || !SetWindowSubclass(statusBox, status_edit_proc, 1, 0))
      return -1;
    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    for (HWND child = GetWindow(hwnd, GW_CHILD); child;
         child = GetWindow(child, GW_HWNDNEXT))
      SendMessageW(child, WM_SETFONT, (WPARAM)font, TRUE);
    refresh();
    return 0;
  }
  case WM_COMMAND:
    switch (LOWORD(wp)) {
    case 102:
      refresh();
      break;
    case 105: {
      wchar_t file[32768] = {};
      OPENFILENAMEW of = {sizeof(of)};
      of.hwndOwner = hwnd;
      of.lpstrFilter = L"Firmware or installer\0*.bin;*.exe\0All files\0*.*\0";
      of.lpstrFile = file;
      of.nMaxFile = 32768;
      of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
      if (GetOpenFileNameW(&of)) {
        selectedSource = file;
        SetWindowTextW(sourceBox, file);
      }
      break;
    }
    case 103:
      if (HIWORD(wp) == CBN_SELCHANGE) {
        selectedSource.clear();
        SetWindowTextW(sourceBox, L"");
      }
      break;
    case 106: {
      int idx = (int)SendMessageW(deviceBox, CB_GETCURSEL, 0, 0),
          selected = (int)SendMessageW(versionBox, CB_GETCURSEL, 0, 0);
      if (idx < 0 || idx >= (int)devices.size()) {
        MessageBoxW(hwnd, L"Select a connected recorder.", L"DM-5 Updater",
                    MB_OK | MB_ICONINFORMATION);
        break;
      }
      if (selected < 0)
        break;
      int fw = (int)SendMessageW(versionBox, CB_GETITEMDATA, selected, 0);
      if (fw < 0 || fw >= (int)std::size(FW))
        break;
      if (is_custom_firmware(FW[fw]) && selectedSource.empty()) {
        MessageBoxW(hwnd,
                    L"Select a custom firmware .bin image using Browse first.",
                    L"DM-5 Updater", MB_OK | MB_ICONINFORMATION);
        break;
      }
      wstring prompt =
          is_custom_firmware(FW[fw])
              ? (L"Install CUSTOM unverified firmware image (" +
                 widen(FW[fw].label) + L"):\n" + selectedSource +
                 L"\n\nWARNING: SHA-256 verification is bypassed (only "
                 L"Partition 1 size and ARM boot headers are checked). A "
                 L"broken bootloader can brick the recorder.\n\nKeep the "
                 L"recorder connected and powered throughout the update. "
                 L"Continue?")
              : (L"Install firmware " + widen(FW[fw].label) +
                 L" on the selected recorder? Keep the recorder "
                 L"connected and powered throughout the update.");
      if (MessageBoxW(hwnd, prompt.c_str(), L"Confirm firmware update",
                      MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        break;
      auto v = devices[idx];
      auto f = FW[fw];
      auto source = selectedSource;
      enable(false);
      thread([v, f, source]() {
        try {
          string installed = update(v, f, source);
          PostMessageW(window, WM_DONE, 0,
                       reinterpret_cast<LPARAM>(new string(installed)));
        } catch (const exception &e) {
          status(L"Update stopped: " + widen(e.what()));
          PostMessageW(window, WM_DONE, 0, 0);
        }
      }).detach();
      break;
    }
    }
    return 0;
  case WM_STATUS: {
    auto p = (wstring *)lp;
    SetWindowTextW(statusBox, p->c_str());
    delete p;
    return 0;
  }
  case WM_DONE:
    if (lp) {
      unique_ptr<string> version(reinterpret_cast<string *>(lp));
      const wstring message = L"Your recorder is running firmware " +
                              widen(*version) + L".";
      HMODULE controls = LoadLibraryW(L"comctl32.dll");
      auto show_dialog = controls ? reinterpret_cast<decltype(&TaskDialog)>(
                                        GetProcAddress(controls, "TaskDialog"))
                                  : nullptr;
      const HRESULT shown = show_dialog ? show_dialog(
          hwnd, nullptr, L"Olympus DM-5 Firmware Updater",
          L"Firmware update complete", message.c_str(), TDCBF_CLOSE_BUTTON,
          TD_INFORMATION_ICON, nullptr) : E_NOTIMPL;
      if (controls)
        FreeLibrary(controls);
      if (FAILED(shown))
        MessageBoxW(hwnd, message.c_str(), L"Firmware update complete",
                    MB_OK | MB_ICONINFORMATION);
      DestroyWindow(hwnd);
      return 0;
    }
    refresh(false);
    enable(true);
    return 0;
  case WM_CLOSE:
    if (!IsWindowEnabled(updateButton)) {
      MessageBoxW(hwnd, L"An update is in progress. Wait until it finishes.",
                  L"DM-5 Updater", MB_OK | MB_ICONINFORMATION);
      return 0;
    }
    DestroyWindow(hwnd);
    return 0;
  case WM_DESTROY:
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}
struct CliOptions {
  string command; // "help", "probe", "update"
  string version; // "", "1.51", "1.30", "ls100-1.40", "custom"
  string device;  // "", "dm5", "ls100" (required for custom images)
  wstring firmware_path;
  wstring drive;
  bool allow_custom = false;
  bool json = false;
  bool yes = false;
};
static string json_escape(const string &s) {
  string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    if (c == '"')
      out += "\\\"";
    else if (c == '\\')
      out += "\\\\";
    else if (c == '\n')
      out += "\\n";
    else if (c == '\r')
      out += "\\r";
    else if (c == '\t')
      out += "\\t";
    else if (c < 0x20) {
      char buf[8];
      sprintf(buf, "\\u%04x", c);
      out += buf;
    } else
      out.push_back((char)c);
  }
  return out;
}
static CliOptions parse_cli_args(const vector<wstring> &args) {
  CliOptions opt;
  for (size_t i = 1; i < args.size(); i++) {
    const wstring &a = args[i];
    if (a == L"--help" || a == L"-h" || a == L"help") {
      opt.command = "help";
      return opt;
    } else if (a == L"--probe" || a == L"probe") {
      opt.command = "probe";
    } else if (a == L"--update" || a == L"update") {
      opt.command = "update";
    } else if (a == L"--json") {
      opt.json = true;
    } else if (a == L"--allow-custom-image") {
      opt.allow_custom = true;
    } else if (a == L"--yes" || a == L"-y") {
      opt.yes = true;
    } else if (a == L"--firmware" && i + 1 < args.size()) {
      opt.firmware_path = args[++i];
    } else if (a == L"--version" && i + 1 < args.size()) {
      opt.version = narrow(args[++i]);
    } else if (a == L"--device" && i + 1 < args.size()) {
      opt.device = narrow(args[++i]);
    } else if (a == L"--drive" && i + 1 < args.size()) {
      opt.drive = upper(args[++i]);
      if (opt.drive.size() == 1)
        opt.drive += L":\\";
      else if (opt.drive.size() == 2 && opt.drive[1] == L':')
        opt.drive += L"\\";
    } else {
      throw Error("Unknown or incomplete argument: " + narrow(a));
    }
  }
  if (opt.command.empty())
    throw Error("Specify --probe, --update, or --help");
  if (opt.command == "update") {
    if (!opt.version.empty() && opt.version != "1.51" &&
        opt.version != "1.30" && opt.version != "ls100-1.40" &&
        opt.version != "custom")
      throw Error("Unsupported --version (expected 1.51, 1.30, ls100-1.40, or custom)");
    if (!opt.device.empty() && opt.device != "dm5" && opt.device != "ls100")
      throw Error("Unsupported --device (expected dm5 or ls100)");
    if (opt.version == "custom" && !opt.allow_custom)
      throw Error("Flashing a custom image requires --allow-custom-image");
    if (opt.version == "custom" && opt.device.empty())
      throw Error("Flashing a custom image requires an explicit target "
                  "model: pass --device dm5 or --device ls100");
    if (opt.allow_custom && opt.firmware_path.empty())
      throw Error("--allow-custom-image requires --firmware <path>");
  }
  return opt;
}
static int cli_device_id(const CliOptions &opt) {
  if (opt.device == "dm5")
    return 21;
  if (opt.device == "ls100")
    return 29;
  return 0;
}
static Firmware resolve_cli_firmware(const CliOptions &opt) {
  const int target = cli_device_id(opt);
  if (!opt.version.empty() && opt.version != "custom") {
    for (const auto &f : FW)
      if (!is_custom_firmware(f) && opt.version == f.selector) {
        if (target && target != f.device_id)
          throw Error("Selected firmware and --device model conflict; "
                      "refusing to stage");
        return f;
      }
    throw Error("Unsupported --version");
  }
  if (opt.version == "custom") {
    if (!target)
      throw Error("Flashing a custom image requires an explicit target "
                  "model: pass --device dm5 or --device ls100");
    return custom_firmware_for(target);
  }
  if (!opt.firmware_path.empty()) {
    auto raw = readfile(opt.firmware_path, PART1_MAX_BYTES);
    for (const auto &f : FW) {
      if (is_custom_firmware(f))
        continue;
      if (valid(raw, f.size, f.digest) ||
          valid(raw, f.installer_size, f.installer_digest)) {
        if (target && target != f.device_id)
          throw Error("Firmware is a known stock image for the other model "
                      "but --device selects a different model; refusing "
                      "to stage");
        return f;
      }
    }
    if (opt.allow_custom) {
      if (!target)
        throw Error("Custom firmware requires an explicit target model: "
                    "pass --device dm5 or --device ls100");
      return custom_firmware_for(target);
    }
    throw Error("Firmware size or SHA-256 does not match a known stock "
                "image (pass --allow-custom-image and --device dm5|ls100 "
                "for custom/dual-boot images)");
  }
  if (target && target != FW[0].device_id)
    throw Error("No default firmware for the selected --device model; "
                "pass --version ls100-1.40 or a custom image");
  return FW[0];
}
static int run_cli(const vector<wstring> &args) {
  // Attach to parent console if stdout isn't already redirected to a pipe/file
  HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
  if (hOut == INVALID_HANDLE_VALUE || !hOut ||
      GetFileType(hOut) == FILE_TYPE_UNKNOWN) {
    AttachConsole(ATTACH_PARENT_PROCESS);
  }
  cliMode = true;
  bool want_json = false;
  for (const auto &a : args)
    if (a == L"--json")
      want_json = true;
  try {
    CliOptions opt = parse_cli_args(args);
    if (opt.command == "help") {
      string usage =
          "Usage:\n"
          "  DM5Updater.exe                       Launch GUI\n"
          "  DM5Updater.exe --probe [--json]      Detect connected Olympus recorders\n"
          "  DM5Updater.exe --update [--version 1.51|1.30|ls100-1.40|custom]\n"
          "                          [--firmware FILE] [--allow-custom-image]\n"
          "                          [--device dm5|ls100] [--drive X:] [--json]\n"
          "  Custom images require --allow-custom-image and an explicit\n"
          "  --device target model.\n";
      write_console_line(STD_OUTPUT_HANDLE, usage);
      return 0;
    }
    auto found = discover(true);
    vector<Volume> unique;
    for (auto &v : found) {
      auto existing = find_if(unique.begin(), unique.end(),
                              [&](const Volume &x) { return x.usb == v.usb; });
      if (existing == unique.end())
        unique.push_back(v);
      else if (existing->firmware_version.empty())
        existing->firmware_version = v.firmware_version;
    }
    if (opt.command == "probe") {
      if (opt.json) {
        string js = "{\"ok\":true,\"command\":\"probe\",\"devices\":[";
        for (size_t i = 0; i < unique.size(); i++) {
          if (i)
            js += ",";
          js += "{\"root\":\"" + json_escape(narrow(unique[i].root)) +
                "\",\"disk\":" + to_string(unique[i].disk) +
                ",\"usb\":\"" + json_escape(narrow(unique[i].usb)) +
                "\",\"model\":\"" + json_escape(model_name(unique[i].device_id)) +
                "\",\"device_id\":" + to_string(unique[i].device_id) +
                ",\"firmware\":\"" + json_escape(unique[i].firmware_version) +
                "\"}";
        }
        js += "]}";
        write_console_line(STD_OUTPUT_HANDLE, js);
      } else if (unique.empty()) {
        write_console_line(STD_OUTPUT_HANDLE, "No Olympus recorder found.");
      } else {
        for (const auto &v : unique) {
          write_console_line(STD_OUTPUT_HANDLE,
                             string(model_name(v.device_id)) + " (" +
                                 narrow(v.root) +
                                 ") disk=" + to_string(v.disk) + " firmware=" +
                                 (v.firmware_version.empty()
                                      ? "unknown"
                                      : v.firmware_version));
        }
      }
      return 0;
    }
    // --update
    const Firmware f = resolve_cli_firmware(opt);
    vector<Volume> matching;
    for (const auto &v : unique) {
      if (opt.drive.empty() || upper(v.root) == opt.drive)
        matching.push_back(v);
    }
    if (matching.empty())
      throw Error("No matching Olympus recorder found");
    if (matching.size() > 1)
      throw Error("Multiple Olympus recorders found; specify --drive X:");
    string installed = update(matching[0], f, opt.firmware_path);
    if (opt.json) {
      string js = "{\"ok\":true,\"command\":\"update\",\"target\":\"" +
                  json_escape(f.selector) + "\",\"installed_version\":\"" +
                  json_escape(installed) + "\",\"root\":\"" +
                  json_escape(narrow(matching[0].root)) + "\"}";
      write_console_line(STD_OUTPUT_HANDLE, js);
    } else {
      write_console_line(STD_OUTPUT_HANDLE,
                         "Update complete. Recorder is running firmware " +
                             installed + ".");
    }
    return 0;
  } catch (const exception &e) {
    if (want_json) {
      write_console_line(STD_OUTPUT_HANDLE,
                         "{\"ok\":false,\"error\":\"" + json_escape(e.what()) +
                             "\"}");
    } else {
      write_console_line(STD_ERROR_HANDLE, string("Error: ") + e.what());
    }
    return 1;
  }
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
  int argc = 0;
  LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv && argc > 1) {
    vector<wstring> args(argv, argv + argc);
    LocalFree(argv);
    return run_cli(args);
  }
  if (argv)
    LocalFree(argv);
  WNDCLASSW wc = {};
  wc.lpfnWndProc = proc;
  wc.hInstance = instance;
  wc.lpszClassName = L"DM5Updater";
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
  RegisterClassW(&wc);
  HWND h = CreateWindowExW(
      WS_EX_CONTROLPARENT, wc.lpszClassName, L"Olympus DM-5 Firmware Updater",
      WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT,
      CW_USEDEFAULT, 620, 445, nullptr, nullptr, instance, nullptr);
  if (!h)
    return 1;
  ShowWindow(h, show);
  SetFocus(deviceBox);
  UpdateWindow(h);
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageW(h, &m)) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
  }
  return 0;
}
