// mfcap: list cameras the way applications see them (Media Foundation) and read frames from one.
//   mfcap                               list cameras
//   mfcap <idx> [frames] [out.bmp|-] [typeIdx]
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <stdio.h>
#include <stdlib.h>

static void PrintType(IMFMediaType* mt, DWORD i)
{
    GUID st = {}; mt->GetGUID(MF_MT_SUBTYPE, &st);
    UINT32 w = 0, h = 0, fn = 0, fd = 0;
    MFGetAttributeSize(mt, MF_MT_FRAME_SIZE, &w, &h);
    MFGetAttributeRatio(mt, MF_MT_FRAME_RATE, &fn, &fd);
    char cc[5] = { (char)(st.Data1 & 0xff), (char)((st.Data1 >> 8) & 0xff), (char)((st.Data1 >> 16) & 0xff), (char)((st.Data1 >> 24) & 0xff), 0 };
    for (int k = 0; k < 4; k++) if (cc[k] < 32 || cc[k] > 126) cc[k] = '?';
    wprintf(L"  type %lu: %hs (%08lX) %ux%u %u/%u fps\n", i, cc, st.Data1, w, h, fn, fd);
}

static bool SaveBmpFromNV12(const wchar_t* path, const BYTE* p, UINT32 w, UINT32 h)
{
    UINT32 stride = (w * 3 + 3) & ~3u; DWORD img = stride * h;
    BYTE* rgb = (BYTE*)malloc(img);
    if (!rgb) return false;
    const BYTE* Y = p; const BYTE* UV = p + (size_t)w * h;
    for (UINT32 y = 0; y < h; y++) {
        BYTE* d = rgb + (size_t)stride * (h - 1 - y);
        for (UINT32 x = 0; x < w; x++) {
            int c = Y[(size_t)y * w + x] - 16, u = UV[(size_t)(y / 2) * w + (x & ~1u)] - 128, v = UV[(size_t)(y / 2) * w + (x | 1)] - 128;
            int r = (298 * c + 409 * v + 128) >> 8, g = (298 * c - 100 * u - 208 * v + 128) >> 8, b = (298 * c + 516 * u + 128) >> 8;
            d[x * 3] = (BYTE)(b < 0 ? 0 : b > 255 ? 255 : b);
            d[x * 3 + 1] = (BYTE)(g < 0 ? 0 : g > 255 ? 255 : g);
            d[x * 3 + 2] = (BYTE)(r < 0 ? 0 : r > 255 ? 255 : r);
        }
    }
    BITMAPFILEHEADER fh = {}; BITMAPINFOHEADER ih = {};
    fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(ih); fh.bfSize = fh.bfOffBits + img;
    ih.biSize = sizeof(ih); ih.biWidth = (LONG)w; ih.biHeight = (LONG)h; ih.biPlanes = 1; ih.biBitCount = 24; ih.biSizeImage = img;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { free(rgb); return false; }
    DWORD wr; WriteFile(f, &fh, sizeof(fh), &wr, NULL); WriteFile(f, &ih, sizeof(ih), &wr, NULL); WriteFile(f, rgb, img, &wr, NULL);
    CloseHandle(f); free(rgb);
    return true;
}

int wmain(int argc, wchar_t** argv)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) { wprintf(L"MFStartup hr=%08lX\n", hr); return 1; }
    IMFAttributes* a = NULL; MFCreateAttributes(&a, 1);
    a->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devs = NULL; UINT32 n = 0;
    hr = MFEnumDeviceSources(a, &devs, &n);
    wprintf(L"MFEnumDeviceSources hr=%08lX count=%u\n", hr, n);
    for (UINT32 i = 0; i < n; i++) {
        WCHAR* name = NULL; WCHAR* link = NULL; UINT32 c = 0;
        devs[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &c);
        devs[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &link, &c);
        wprintf(L"%u: %s | %s\n", i, name ? name : L"?", link ? link : L"?");
        CoTaskMemFree(name); CoTaskMemFree(link);
    }
    if (argc < 2) { MFShutdown(); return 0; }
    UINT32 idx = (UINT32)_wtoi(argv[1]);
    if (idx >= n) { wprintf(L"no such camera\n"); return 1; }
    int frames = argc > 2 ? _wtoi(argv[2]) : 60;
    const wchar_t* out = (argc > 3 && wcscmp(argv[3], L"-") != 0) ? argv[3] : NULL;
    int typeIdx = argc > 4 ? _wtoi(argv[4]) : -1;

    IMFMediaSource* src = NULL;
    hr = devs[idx]->ActivateObject(IID_PPV_ARGS(&src));
    wprintf(L"ActivateObject hr=%08lX\n", hr);
    if (FAILED(hr)) { MFShutdown(); return 2; }
    IMFSourceReader* rd = NULL;
    hr = MFCreateSourceReaderFromMediaSource(src, NULL, &rd);
    wprintf(L"CreateSourceReader hr=%08lX\n", hr);
    if (FAILED(hr)) { src->Shutdown(); src->Release(); MFShutdown(); return 3; }
    DWORD s0 = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
    for (DWORD t = 0; t < 64; t++) {
        IMFMediaType* mt = NULL;
        if (FAILED(rd->GetNativeMediaType(s0, t, &mt))) break;
        PrintType(mt, t);
        if ((int)t == typeIdx) { hr = rd->SetCurrentMediaType(s0, NULL, mt); wprintf(L"  SetCurrentMediaType(%lu) hr=%08lX\n", t, hr); }
        mt->Release();
    }
    IMFMediaType* cur = NULL; UINT32 w = 0, h = 0; GUID sub = {};
    if (SUCCEEDED(rd->GetCurrentMediaType(s0, &cur))) {
        wprintf(L"current:\n"); PrintType(cur, 0);
        MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &h); cur->GetGUID(MF_MT_SUBTYPE, &sub); cur->Release();
    }
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    int got = 0; ULONGLONG bytes = 0; LONGLONG firstTs = 0, lastTs = 0;
    for (int i = 0; got < frames && i < frames * 4; i++) {
        DWORD si = 0, fl = 0; LONGLONG ts = 0; IMFSample* s = NULL;
        hr = rd->ReadSample(s0, 0, &si, &fl, &ts, &s);
        if (FAILED(hr) || got < 3 || fl) wprintf(L"ReadSample hr=%08lX flags=%lX ts=%lld sample=%d\n", hr, fl, ts, s != NULL);
        if (FAILED(hr) || (fl & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) { if (s) s->Release(); break; }
        if (s) {
            DWORD len = 0; s->GetTotalLength(&len); bytes += len;
            if (!got) firstTs = ts;
            lastTs = ts; got++;
            if (out && got == frames && sub == MFVideoFormat_NV12) {
                IMFMediaBuffer* b = NULL;
                if (SUCCEEDED(s->ConvertToContiguousBuffer(&b))) {
                    BYTE* p = NULL; DWORD cl = 0;
                    if (SUCCEEDED(b->Lock(&p, NULL, &cl))) {
                        if (cl >= w * h * 3 / 2) wprintf(L"saved %s: %d\n", out, (int)SaveBmpFromNV12(out, p, w, h));
                        else wprintf(L"buffer too small: %lu\n", cl);
                        b->Unlock();
                    }
                    b->Release();
                }
            }
            s->Release();
        }
    }
    QueryPerformanceCounter(&t1);
    double sec = double(t1.QuadPart - t0.QuadPart) / f.QuadPart;
    wprintf(L"frames %d in %.2f s = %.2f fps, bytes %llu, timestamp span %.2f s\n", got, sec, sec > 0 ? got / sec : 0.0, bytes, (lastTs - firstTs) / 1e7);
    rd->Release(); src->Shutdown(); src->Release();
    MFShutdown(); CoUninitialize();
    return 0;
}
