#pragma once
// USB Cam Studio - Pure-COM DirectShow Virtual Capture Source
// Friendly Name: "USB Cam Studio Virtual Camera"
// Compiles cleanly on both MSVC and MinGW-w64 without deprecated BaseClasses.

#include <windows.h>

// {7A6B4C12-91E4-4D3A-B8E1-5C2F0A9D8E41}
static const GUID CLSID_UsbCamStudioVCam = {
    0x7a6b4c12, 0x91e4, 0x4d3a, { 0xb8, 0xe1, 0x5c, 0x2f, 0x0a, 0x9d, 0x8e, 0x41 }
};

static const wchar_t* USBCAM_VCAM_CLSID_STR = L"{7A6B4C12-91E4-4D3A-B8E1-5C2F0A9D8E41}";
static const wchar_t* USBCAM_VCAM_NAME      = L"USB Cam Studio Virtual Camera";
