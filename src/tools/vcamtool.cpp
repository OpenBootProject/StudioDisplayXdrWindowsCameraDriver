// vcamtool.cpp - registers a session-lifetime Windows virtual camera backed by our custom media source
// usage: vcamtool <seconds>   (keeps the camera alive for that long)
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfvirtualcamera.h>
#include <stdio.h>

int wmain(int argc, wchar_t** argv)
{
    int secs = argc > 1 ? _wtoi(argv[1]) : 60;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = MFStartup(MF_VERSION);
    printf("MFStartup hr=%08lX\n", hr);
    IMFVirtualCamera* vc = nullptr;
    hr = MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_Session, MFVirtualCameraAccess_CurrentUser,
                               L"XDR Test Camera", L"{7B1F3E52-9C4A-4D8E-A6B3-2F50C8D9E147}", nullptr, 0, &vc);
    printf("MFCreateVirtualCamera hr=%08lX\n", hr);
    if (FAILED(hr)) return 1;
    hr = vc->Start(nullptr);
    printf("Start hr=%08lX\n", hr);
    if (SUCCEEDED(hr)) {
        Sleep(secs * 1000);
    }
    vc->Remove();
    vc->Release();
    MFShutdown();
    printf("done\n");
    return 0;
}
