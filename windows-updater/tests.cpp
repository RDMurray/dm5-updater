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
