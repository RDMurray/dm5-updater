#define wWinMain updater_wWinMain
#include "main.cpp"
#undef wWinMain
#include <iostream>
#include <memory>
#include <oleacc.h>

static void test_accessible_status() {
  const wchar_t *status = L"Waiting for the recorder to return.";
  SetWindowTextW(statusBox, status);
  IAccessible *accessible = nullptr;
  if (FAILED(AccessibleObjectFromWindow(statusBox, OBJID_CLIENT,
                                        IID_IAccessible,
                                        reinterpret_cast<void **>(&accessible))))
    throw Error("Status edit has no Windows accessibility object");
  VARIANT self = {};
  self.vt = VT_I4;
  self.lVal = CHILDID_SELF;
  BSTR value = nullptr;
  HRESULT result = accessible->get_accValue(self, &value);
  bool readable = SUCCEEDED(result) && value && wcscmp(value, status) == 0;
  SysFreeString(value);
  accessible->Release();
  if (!readable)
    throw Error("Status text is unavailable through Windows accessibility");
}

static void test_keyboard_navigation() {
  HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSW wc = {};
  wc.lpfnWndProc = proc;
  wc.hInstance = instance;
  wc.lpszClassName = L"DM5KeyboardTest";
  check(RegisterClassW(&wc) != 0, "Cannot register test window");
  HWND dialog = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"",
                                WS_POPUP | WS_VISIBLE, 0, 0, 1, 1, nullptr,
                                nullptr, instance, nullptr);
  check(dialog != nullptr, "Cannot create test window");
  // The firmware selector is populated from the profiles, each option
  // bound to its profile: labels cannot drift onto the wrong entry.
  if (SendMessageW(versionBox, CB_GETCOUNT, 0, 0) != (LRESULT)std::size(FW))
    throw Error("Firmware selector does not list every profile");
  for (int i = 0; i < (int)std::size(FW); i++) {
    if (SendMessageW(versionBox, CB_GETITEMDATA, i, 0) != i)
      throw Error("Firmware selector option is bound to the wrong profile");
    wchar_t text[128] = {};
    SendMessageW(versionBox, CB_GETLBTEXT, i, (LPARAM)text);
    if (wstring(text) != widen(FW[i].label))
      throw Error("Firmware selector label does not match its profile");
  }
  wchar_t status_class[16] = {};
  GetClassNameW(statusBox, status_class, 16);
  const LONG_PTR status_style = GetWindowLongPtrW(statusBox, GWL_STYLE);
  if (_wcsicmp(status_class, L"Edit") != 0 ||
      (status_style & (ES_READONLY | ES_MULTILINE | WS_TABSTOP)) !=
          (ES_READONLY | ES_MULTILINE | WS_TABSTOP))
    throw Error("Status must be a focusable, read-only multiline edit");
  test_accessible_status();

  BYTE original[256] = {};
  check(GetKeyboardState(original), "Cannot get keyboard state");
  auto tab = [&](HWND from, HWND expected, bool backwards = false,
                 bool directly_to_edit = false) {
    BYTE keys[256];
    copy(begin(original), end(original), keys);
    keys[VK_SHIFT] = backwards ? 0x80 : 0;
    check(SetKeyboardState(keys), "Cannot set test keyboard state");
    SetFocus(from);
    MSG message = {};
    message.hwnd = from;
    message.message = WM_KEYDOWN;
    message.wParam = VK_TAB;
    bool handled = true;
    if (from == statusBox &&
        (SendMessageW(statusBox, WM_GETDLGCODE, VK_TAB,
                      reinterpret_cast<LPARAM>(&message)) &
         (DLGC_WANTTAB | DLGC_WANTMESSAGE)))
      throw Error("Status edit claims Tab from the dialog manager");
    if (directly_to_edit)
      DispatchMessageW(&message);
    else
      handled = IsDialogMessageW(dialog, &message) != FALSE;
    SetKeyboardState(original);
    if (!handled || GetFocus() != expected)
      throw Error("Tab moved focus to the wrong control");
  };

  tab(updateButton, statusBox);
  tab(statusBox, deviceBox);
  tab(deviceBox, statusBox, true);
  tab(statusBox, updateButton, true);
  tab(statusBox, deviceBox, false, true);
  tab(statusBox, updateButton, true, true);
  enable(false);
  if (GetFocus() != statusBox)
    throw Error("Starting an update did not focus status");
  tab(statusBox, sourceBox);
  tab(sourceBox, statusBox, true);
  enable(true);
  if (GetFocus() != updateButton)
    throw Error("Finishing an update did not restore focus");
  DestroyWindow(dialog);
}

static void test_custom_and_cli() {
  // 1. Custom firmware validation: valid synthetic dual-boot shape passes
  vector<unsigned char> good_img(0x4000, 0);
  good_img[0] = 0x77;
  good_img[3] = 0xEB;
  good_img[0x1000] = 0x18;
  good_img[0x1001] = 0xF0;
  good_img[0x1002] = 0x9F;
  good_img[0x1003] = 0xE5;
  validate_custom_firmware(good_img);

  auto expect_throw = [](auto fn, const char *desc) {
    bool threw = false;
    try {
      fn();
    } catch (const Error &) {
      threw = true;
    }
    if (!threw)
      throw Error(string("Expected Error for: ") + desc);
  };

  // Bad Stage-1 opcode
  auto bad_s1 = good_img;
  bad_s1[3] = 0x00;
  expect_throw([&] { validate_custom_firmware(bad_s1); }, "bad stage1");

  // Bad SDRAM reset vector
  auto bad_sdram = good_img;
  bad_sdram[0x1000] = 0x00;
  expect_throw([&] { validate_custom_firmware(bad_sdram); }, "bad sdram vec");

  // Too small
  vector<unsigned char> tiny(512, 0xEB);
  expect_throw([&] { validate_custom_firmware(tiny); }, "too small");

  // CLI argument parsing
  auto p = parse_cli_args({L"DM5Updater.exe", L"--probe", L"--json"});
  if (p.command != "probe" || !p.json)
    throw Error("CLI --probe --json parse failed");

  auto u = parse_cli_args({L"DM5Updater.exe", L"--update", L"--firmware",
                           L"dualboot.bin", L"--allow-custom-image", L"--drive",
                           L"e:", L"--json"});
  if (u.command != "update" || !u.allow_custom || !u.json ||
      u.firmware_path != L"dualboot.bin" || u.drive != L"E:\\")
    throw Error("CLI --update parse failed");

  // Reject custom version without --allow-custom-image
  expect_throw(
      [] {
        parse_cli_args({L"DM5Updater.exe", L"--update", L"--version",
                        L"custom", L"--firmware", L"x.bin"});
      },
      "custom without --allow-custom-image");

  // Reject unknown option
  expect_throw(
      [] { parse_cli_args({L"DM5Updater.exe", L"--bogus"}); },
      "unknown CLI option");

  // LS-100 custom images are capped at the LS-100 Partition 1 size, one
  // byte over is rejected even though it fits the larger DM-5 limit.
  const Firmware &ls100_custom = custom_firmware_for(29);
  if (ls100_custom.part1_max != 67043840ULL ||
      string(ls100_custom.stage_name) != "t4018_firm.bin")
    throw Error("LS-100 custom profile is wrong");
  vector<unsigned char> oversized(ls100_custom.part1_max + 1, 0);
  oversized[3] = 0xEB;
  oversized[0x1000] = 0x18;
  oversized[0x1001] = 0xF0;
  oversized[0x1002] = 0x9F;
  oversized[0x1003] = 0xE5;
  expect_throw(
      [&] { validate_custom_firmware(oversized, ls100_custom.part1_max); },
      "LS-100 custom image one byte over the limit");

  // Custom images require an explicit target model on the CLI.
  expect_throw(
      [] {
        parse_cli_args({L"DM5Updater.exe", L"--update", L"--version",
                        L"custom", L"--firmware", L"x.bin",
                        L"--allow-custom-image"});
      },
      "custom without --device");
  auto c = parse_cli_args({L"DM5Updater.exe", L"--update", L"--version",
                           L"custom", L"--firmware", L"x.bin",
                           L"--allow-custom-image", L"--device", L"ls100"});
  Firmware resolved = resolve_cli_firmware(c);
  if (!is_custom_firmware(resolved) || resolved.device_id != 29 ||
      resolved.part1_max != 67043840ULL)
    throw Error("CLI custom LS-100 profile resolution failed");

  // A stock selector conflicting with --device is refused.
  auto conflict = parse_cli_args({L"DM5Updater.exe", L"--update", L"--version",
                                  L"ls100-1.40", L"--device", L"dm5"});
  expect_throw([&] { resolve_cli_firmware(conflict); },
               "ls100-1.40 with --device dm5");

  // An explicitly selected custom profile must not stage the other
  // model's known stock image. Fake a stock profile whose digest matches
  // the synthetic image, then check both target models.
  string digest = sha256(good_img);
  Firmware fake_stock[] = {{"1.51", "1.51", "fake DM-5 stock", good_img.size(),
                            digest.c_str(), 0, "", 21, "t2020_firm.bin",
                            PART1_MAX_BYTES, true}};
  expect_throw(
      [&] {
        reject_conflicting_stock(good_img, 29, fake_stock,
                                 std::size(fake_stock));
      },
      "custom LS-100 profile with DM-5 stock image");
  reject_conflicting_stock(good_img, 21, fake_stock, std::size(fake_stock));

  // LS-100 1.40 downloads automatically from the preserved archive.org
  // copy; DM-5 1.30 and custom profiles have no download source.
  const DownloadSource *ls100_dl = download_source(FW[2]);
  if (!ls100_dl || string(ls100_dl->host) != "archive.org" ||
      string(ls100_dl->path) !=
          "/download/olympus-ls-100-firmware-v140/LS100_FWUPDATE_V140.exe")
    throw Error("LS-100 download source is wrong");
  if (download_source(FW[1]) || download_source(ls100_custom))
    throw Error("Profile without a download source gained one");

  // Recorder labels derive from the model ID.
  if (string(model_name(29)) != "Olympus LS-100" ||
      string(model_name(21)) != "Olympus DM-5")
    throw Error("Recorder model labels are wrong");

  // The LS-100 selector is separate from the expected installed version:
  // a recorder reporting "Ver 1.400" passes verification for ls100-1.40.
  Firmware ls100_stock = resolve_cli_firmware(parse_cli_args(
      {L"DM5Updater.exe", L"--update", L"--version", L"ls100-1.40"}));
  string reported = parse_firmware_version(
      vector<unsigned char>{'V', 'e', 'r', ' ', '1', '.', '4', '0', '0'});
  if (string(ls100_stock.selector) != "ls100-1.40" ||
      string(ls100_stock.version) != "1.40" || reported != ls100_stock.version)
    throw Error("LS-100 installed-version verification would fail");
}

int wmain(int argc, wchar_t **argv) {
  try {
    if (argc == 2 && wstring(argv[1]) == L"--keyboard") {
      test_keyboard_navigation();
      test_custom_and_cli();
      std::cout << "Keyboard navigation, custom-image checks, and CLI parsing passed.\n";
      return 0;
    }
    if (argc != 3)
      throw Error("Supply both original installers");
    const auto parse = [](const string &reply) {
      return parse_firmware_version({reply.begin(), reply.end()});
    };
    if (parse(string("\0\0", 2) + "Ver 1.30") != "1.30" ||
        parse("Ver 1.510 ") != "1.51" || parse("Ver 1.511") != "1.511" ||
        !parse("Ver 1.").empty() || !parse("unknown").empty())
      throw Error("Recorder firmware version parsing is incorrect");
    const RecorderDisk original{1, L"USB-PID-0240", L"RECORDER-SERIAL&0"};
    if (!same_recorder_disk(original, {4, L"USB-PID-0241", L"RECORDER-SERIAL&0"}) ||
        same_recorder_disk(original, {1, L"USB-PID-0240", L"RECORDER-SERIAL&1"}) ||
        same_recorder_disk(original, {1, L"USB-PID-0240", L"OTHER-SERIAL&0"}))
      throw Error("Reconnected disk was matched to the wrong recorder or LUN");
    for (int i = 0; i < 2; i++) {
      auto raw = readfile(argv[i + 1]);
      auto image = extract(raw, FW[i]);
      if (!valid(image, FW[i].size, FW[i].digest))
        throw Error("firmware mismatch");
      auto direct = extract(image, FW[i]);
      if (direct != image)
        throw Error("direct image mismatch");
      image[0] ^= 1;
      bool rejected = false;
      try {
        extract(image, FW[i]);
      } catch (const Error &) {
        rejected = true;
      }
      if (!rejected)
        throw Error("corrupt image accepted");
    }
    Volume v{L"", L"", 0, 1048576, 512};
    auto c = readcdb(v);
    if (c != vector<unsigned char>({0x28, 8, 0, 0, 8, 0, 0, 0, 1, 0}))
      throw Error("READ(10) CDB incorrect");
    v.start = static_cast<long long>(0x100000000ULL) * 512;
    c = readcdb(v);
    if (c.size() != 16 || c[0] != 0x88 || c[5] != 1 || c[13] != 1)
      throw Error("READ(16) CDB incorrect");
    std::cout << "Firmware extraction, hashes, corruption rejection, version "
                 "parsing and read CDBs passed.\n";
    return 0;
  } catch (const exception &e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
