"""Windows: what each COM port really is, read straight from PnP with ctypes.

pyserial's lister shows the driver's FriendlyName, and Microsoft's usbser.inf hardcodes
that to "USB Serial Device (COMx)" for every CDC-ACM board. The USB product string the
board reported is kept in DEVPKEY_Device_BusReportedDeviceDesc. And two devices can claim
one COM number (a Bluetooth SPP port and a USB stick): then "COM3" opens whichever got
there first, while the device interface path (\\\\?\\USB#VID_...#{86e0d1e0-...}) always
opens the one device it names.

`records()` never raises: anything that goes wrong gives an empty list, and the caller
falls back to what pyserial says. No subprocess, so it is cheap enough to poll.
"""

from __future__ import annotations

import sys
from dataclasses import dataclass

COMPORT_GUID = "{86e0d1e0-8089-11d0-9ce4-08003e301f73}"


@dataclass(frozen=True)
class WinPort:
    """One serial port as Windows knows it."""

    com: str                # "COM3"
    instance: str           # "USB\\VID_0451&PID_16A8\\00124B001CD4A8B5"
    bus_desc: str           # what the device itself reported; "" when it reported nothing
    path: str               # "\\\\?\\usb#vid_0451&pid_16a8#...#{86e0d1e0-...}"


def records() -> list[WinPort]:
    if sys.platform != "win32":
        return []
    try:
        return _enumerate()
    except Exception:  # noqa: BLE001 - only a nicer name: the port list must survive this
        return []


def _enumerate() -> list[WinPort]:
    import ctypes
    import winreg
    from ctypes import wintypes

    class GUID(ctypes.Structure):
        _fields_ = [("d1", wintypes.DWORD), ("d2", wintypes.WORD), ("d3", wintypes.WORD),
                    ("d4", ctypes.c_ubyte * 8)]

    class DevInfo(ctypes.Structure):        # SP_DEVINFO_DATA
        _fields_ = [("size", wintypes.DWORD), ("guid", GUID), ("inst", wintypes.DWORD),
                    ("reserved", ctypes.c_void_p)]

    class Interface(ctypes.Structure):      # SP_DEVICE_INTERFACE_DATA
        _fields_ = [("size", wintypes.DWORD), ("guid", GUID), ("flags", wintypes.DWORD),
                    ("reserved", ctypes.c_void_p)]

    class PropKey(ctypes.Structure):        # DEVPROPKEY
        _fields_ = [("guid", GUID), ("pid", wintypes.ULONG)]

    comport = GUID(0x86E0D1E0, 0x8089, 0x11D0,
                   (ctypes.c_ubyte * 8)(0x9C, 0xE4, 0x08, 0x00, 0x3E, 0x30, 0x1F, 0x73))
    bus_desc_key = PropKey(
        GUID(0x540B947E, 0x8B40, 0x45BC,
             (ctypes.c_ubyte * 8)(0xA8, 0xA2, 0x6A, 0x0B, 0x89, 0x4C, 0xBD, 0xA2)), 4)

    # a private handle: pyserial sets its own argtypes on ctypes.windll.setupapi
    api = ctypes.WinDLL("setupapi", use_last_error=True)
    ptr = ctypes.POINTER
    api.SetupDiGetClassDevsW.restype = ctypes.c_void_p
    api.SetupDiGetClassDevsW.argtypes = [ptr(GUID), wintypes.LPCWSTR, wintypes.HWND,
                                         wintypes.DWORD]
    api.SetupDiEnumDeviceInterfaces.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ptr(GUID),
                                                wintypes.DWORD, ptr(Interface)]
    api.SetupDiGetDeviceInterfaceDetailW.argtypes = [
        ctypes.c_void_p, ptr(Interface), ctypes.c_void_p, wintypes.DWORD,
        ptr(wintypes.DWORD), ptr(DevInfo)]
    api.SetupDiGetDeviceInstanceIdW.argtypes = [ctypes.c_void_p, ptr(DevInfo), wintypes.LPWSTR,
                                                wintypes.DWORD, ptr(wintypes.DWORD)]
    api.SetupDiGetDevicePropertyW.argtypes = [
        ctypes.c_void_p, ptr(DevInfo), ptr(PropKey), ptr(wintypes.ULONG), ctypes.c_void_p,
        wintypes.DWORD, ptr(wintypes.DWORD), wintypes.DWORD]
    api.SetupDiOpenDevRegKey.restype = ctypes.c_void_p
    api.SetupDiOpenDevRegKey.argtypes = [ctypes.c_void_p, ptr(DevInfo), wintypes.DWORD,
                                         wintypes.DWORD, wintypes.DWORD, wintypes.DWORD]
    api.SetupDiDestroyDeviceInfoList.argtypes = [ctypes.c_void_p]

    invalid = ctypes.c_void_p(-1).value
    devs = api.SetupDiGetClassDevsW(ctypes.byref(comport), None, None, 0x12)  # PRESENT | INTERFACE
    if devs in (None, invalid):
        return []
    found: list[WinPort] = []
    try:
        index = 0
        while True:
            face = Interface()
            face.size = ctypes.sizeof(face)
            if not api.SetupDiEnumDeviceInterfaces(devs, None, ctypes.byref(comport), index,
                                                   ctypes.byref(face)):
                break
            index += 1
            need = wintypes.DWORD()
            api.SetupDiGetDeviceInterfaceDetailW(devs, ctypes.byref(face), None, 0,
                                                 ctypes.byref(need), None)
            if need.value < 6:
                continue
            # SP_DEVICE_INTERFACE_DETAIL_DATA_W: a DWORD size, then the path. cbSize is the
            # size of the fixed part as the compiler pads it: 8 on 64-bit, 6 on 32-bit.
            buf = ctypes.create_string_buffer(need.value + 2)
            fixed = 8 if ctypes.sizeof(ctypes.c_void_p) == 8 else 6
            ctypes.cast(buf, ptr(wintypes.DWORD))[0] = fixed
            info = DevInfo()
            info.size = ctypes.sizeof(info)
            if not api.SetupDiGetDeviceInterfaceDetailW(devs, ctypes.byref(face), buf, need.value,
                                                        None, ctypes.byref(info)):
                continue
            path = ctypes.wstring_at(ctypes.addressof(buf) + 4)

            name = ctypes.create_unicode_buffer(512)
            if not api.SetupDiGetDeviceInstanceIdW(devs, ctypes.byref(info), name, 512, None):
                continue
            com = ""
            # DICS_FLAG_GLOBAL, hardware profile 0, DIREG_DEV, KEY_READ
            key = api.SetupDiOpenDevRegKey(devs, ctypes.byref(info), 1, 0, 1, 0x20019)
            if key not in (None, invalid):
                try:
                    com = str(winreg.QueryValueEx(key, "PortName")[0])
                except OSError:
                    pass
                finally:
                    winreg.CloseKey(key)
            if not com:
                continue
            kind = wintypes.ULONG()
            text = ctypes.create_unicode_buffer(256)
            ok = api.SetupDiGetDevicePropertyW(
                devs, ctypes.byref(info), ctypes.byref(bus_desc_key), ctypes.byref(kind), text,
                ctypes.sizeof(text), None, 0)
            # 0x12 = DEVPROP_TYPE_STRING
            found.append(WinPort(com, name.value, text.value.strip() if ok and kind.value == 0x12
                                 else "", path))
    finally:
        api.SetupDiDestroyDeviceInfoList(devs)
    return found
