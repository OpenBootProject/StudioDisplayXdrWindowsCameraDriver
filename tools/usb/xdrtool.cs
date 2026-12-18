// xdrtool: UVC class requests to the Studio Display camera function through WinUSB.
//   xdrtool list
//   xdrtool <idx> info                      GET_INFO/GET_LEN/GET_CUR of ROI and XU 2,3,4,5,8
//   xdrtool <idx> roi-on | roi-off          read-modify-write bmAutoControls bit 5 (0x20) on CT ROI (selector 0x14)
//   xdrtool <idx> roi-oneshot               bmAutoControls |= 0x10
//   xdrtool <idx> reset                     XU sel 4 = 1  (camera reset)
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

class X {
    static Guid IF_GUID = new Guid("B2D3E8A1-5C47-4F0A-9E21-7A6D40C1F3B9");
    [StructLayout(LayoutKind.Sequential)] struct SP_DEVICE_INTERFACE_DATA { public int cbSize; public Guid g; public int Flags; public IntPtr r; }
    [DllImport("setupapi.dll", SetLastError = true)] static extern IntPtr SetupDiGetClassDevs(ref Guid g, IntPtr e, IntPtr h, uint f);
    [DllImport("setupapi.dll", SetLastError = true)] static extern bool SetupDiEnumDeviceInterfaces(IntPtr s, IntPtr d, ref Guid g, uint i, ref SP_DEVICE_INTERFACE_DATA o);
    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Auto)] static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr s, ref SP_DEVICE_INTERFACE_DATA d, IntPtr det, int sz, out int req, IntPtr dev);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Auto)] static extern SafeFileHandle CreateFile(string n, uint a, uint s, IntPtr sa, uint c, uint f, IntPtr t);
    [DllImport("winusb.dll", SetLastError = true)] static extern bool WinUsb_Initialize(SafeFileHandle h, out IntPtr w);
    [DllImport("winusb.dll", SetLastError = true)] static extern bool WinUsb_Free(IntPtr w);
    [DllImport("winusb.dll", SetLastError = true)] static extern bool WinUsb_ControlTransfer(IntPtr w, SETUP sp, byte[] buf, uint len, out uint xfer, IntPtr ov);
    [StructLayout(LayoutKind.Sequential, Pack = 1)] struct SETUP { public byte bm; public byte req; public ushort val; public ushort idx; public ushort len; }

    static List<string> Paths() {
        var l = new List<string>(); Guid g = IF_GUID;
        IntPtr s = SetupDiGetClassDevs(ref g, IntPtr.Zero, IntPtr.Zero, 0x12);
        for (uint i = 0; ; i++) {
            var d = new SP_DEVICE_INTERFACE_DATA(); d.cbSize = Marshal.SizeOf(d);
            if (!SetupDiEnumDeviceInterfaces(s, IntPtr.Zero, ref g, i, ref d)) break;
            int req; SetupDiGetDeviceInterfaceDetail(s, ref d, IntPtr.Zero, 0, out req, IntPtr.Zero);
            IntPtr buf = Marshal.AllocHGlobal(req); Marshal.WriteInt32(buf, IntPtr.Size == 8 ? 8 : 6);
            if (SetupDiGetDeviceInterfaceDetail(s, ref d, buf, req, out req, IntPtr.Zero)) l.Add(Marshal.PtrToStringAuto(new IntPtr(buf.ToInt64() + 4)));
            Marshal.FreeHGlobal(buf);
        }
        return l;
    }
    static string Hex(byte[] b, int n) { var s = new System.Text.StringBuilder(); for (int i = 0; i < n; i++) s.AppendFormat("{0:x2}", b[i]); return s.ToString(); }

    static IntPtr W;
    // UVC: bmRequestType A1 (class, interface, IN) / 21 (OUT); wValue = selector<<8; wIndex = unit<<8 | interface
    static int Get(byte rq, int unit, int sel, byte[] buf, int len) {
        var sp = new SETUP { bm = 0xA1, req = rq, val = (ushort)(sel << 8), idx = (ushort)(unit << 8), len = (ushort)len };
        uint x; if (!WinUsb_ControlTransfer(W, sp, buf, (uint)len, out x, IntPtr.Zero)) return -Marshal.GetLastWin32Error(); return (int)x;
    }
    static int Set(int unit, int sel, byte[] data) {
        var sp = new SETUP { bm = 0x21, req = 0x01, val = (ushort)(sel << 8), idx = (ushort)(unit << 8), len = (ushort)data.Length };
        uint x; if (!WinUsb_ControlTransfer(W, sp, data, (uint)data.Length, out x, IntPtr.Zero)) return -Marshal.GetLastWin32Error(); return (int)x;
    }
    static void Info(string name, int unit, int sel, int maxlen) {
        byte[] b = new byte[64];
        int r = Get(0x86, unit, sel, b, 1);          // GET_INFO
        string info = r > 0 ? "info=0x" + b[0].ToString("x2") : "info err " + (-r);
        byte[] l = new byte[2]; int rl = Get(0x85, unit, sel, l, 2);   // GET_LEN
        string len = rl > 0 ? "len=" + (l[0] | l[1] << 8) : "len err " + (-rl);
        byte[] c = new byte[64]; int rc = Get(0x81, unit, sel, c, maxlen);   // GET_CUR
        Console.WriteLine("  {0,-14} unit {1} sel 0x{2:x2}: {3} {4} GET_CUR {5}", name, unit, sel, info, len, rc > 0 ? Hex(c, rc) : "err " + (-rc));
    }

    // ---- streaming (isochronous MJPEG) ----
    [DllImport("winusb.dll", SetLastError = true)] static extern bool WinUsb_GetAssociatedInterface(IntPtr h, byte idx, out IntPtr assoc);
    [DllImport("winusb.dll", SetLastError = true)] static extern bool WinUsb_SetCurrentAlternateSetting(IntPtr h, byte alt);
    [DllImport("winusb.dll", SetLastError = true)] static extern bool WinUsb_RegisterIsochBuffer(IntPtr h, byte pipe, IntPtr buf, uint len, out IntPtr bh);
    [DllImport("winusb.dll", SetLastError = true)] static extern bool WinUsb_ReadIsochPipeAsap(IntPtr bh, uint off, uint len, bool cont, uint n, IntPtr iso, IntPtr ov);
    [DllImport("winusb.dll", SetLastError = true)] static extern bool WinUsb_GetOverlappedResult(IntPtr h, IntPtr ov, out uint bytes, bool wait);
    [DllImport("winusb.dll", SetLastError = true)] static extern bool WinUsb_UnregisterIsochBuffer(IntPtr bh);
    [DllImport("kernel32.dll")] static extern IntPtr CreateEvent(IntPtr a, bool manual, bool init, string name);

    static IntPtr CW = IntPtr.Zero; static int FMT = Environment.GetEnvironmentVariable("XDR_FMT") != null ? int.Parse(Environment.GetEnvironmentVariable("XDR_FMT")) : 6; static int SKIP = Environment.GetEnvironmentVariable("XDR_SKIP") != null ? int.Parse(Environment.GetEnvironmentVariable("XDR_SKIP")) : 3;
    static int CtlReq(byte bm, byte rq, int unitIdx, int sel, byte[] buf) {
        var sp = new SETUP { bm = bm, req = rq, val = (ushort)(sel << 8), idx = (ushort)unitIdx, len = (ushort)buf.Length };
        uint x; if (!WinUsb_ControlTransfer(CW == IntPtr.Zero ? W : CW, sp, buf, (uint)buf.Length, out x, IntPtr.Zero)) return -Marshal.GetLastWin32Error(); return (int)x;
    }
    static int CtlSet(int unitIdx, int sel, byte[] data) {   // class OUT to interface unitIdx (wIndex raw)
        var sp = new SETUP { bm = 0x21, req = 0x01, val = (ushort)(sel << 8), idx = (ushort)unitIdx, len = (ushort)data.Length };
        return CtlReq(0x21, 0x01, unitIdx, sel, data);
    }
    static int CtlGet(int unitIdx, int sel, byte[] buf) {
        var sp = new SETUP { bm = 0xA1, req = 0x81, val = (ushort)(sel << 8), idx = (ushort)unitIdx, len = (ushort)buf.Length };
        return CtlReq(0xA1, 0x81, unitIdx, sel, buf);
    }

    static void Stream(int frameIdx, string outdir, int nFrames, int seconds) {
        System.IO.Directory.CreateDirectory(outdir);
        IntPtr W1; if (!WinUsb_GetAssociatedInterface(W, 0, out W1)) { Console.WriteLine("GetAssociatedInterface failed " + Marshal.GetLastWin32Error()); return; }
        CW = W1;
        foreach (byte q in new byte[] { 0x82, 0x83, 0x87 }) { byte[] d = new byte[48]; int rr = CtlReq(0xA1, q, 0x0001, 0x01, d); Console.WriteLine("probe req 0x{0:x2} -> {1} {2}", q, rr, rr > 0 ? Hex(d, rr) : ""); }
        byte[] probe = new byte[48];
        probe[0] = 1; probe[2] = (byte)FMT; probe[3] = (byte)frameIdx; BitConverter.GetBytes(333333u).CopyTo(probe, 4);   // bmHint=interval, format 6 (MJPEG), frame, 30 fps
        int r = CtlSet(0x0001, 0x01, probe); Console.WriteLine("SET_CUR probe -> " + r);
        byte[] got = new byte[48]; r = CtlGet(0x0001, 0x01, got); Console.WriteLine("GET_CUR probe -> " + r + " " + Hex(got, Math.Max(r, 0)));
        if (r < 34) return;
        uint maxPayload = BitConverter.ToUInt32(got, 22), maxFrame = BitConverter.ToUInt32(got, 18);
        Console.WriteLine("fmt={0} frm={1} interval={2} maxFrame={3} maxPayload={4}", got[2], got[3], BitConverter.ToUInt32(got, 4), maxFrame, maxPayload);
        r = CtlSet(0x0001, 0x02, got); Console.WriteLine("SET_CUR commit -> " + r);
        int[] altSz = FMT == 5 ? new[] { 540, 1080, 2190, 2700 } : new[] { 2190, 2700 }; byte alt = 1; for (int ai = 0; ai < altSz.Length; ai++) { if (altSz[ai] >= maxPayload) { alt = (byte)(ai + 1); break; } alt = (byte)altSz.Length; } if (Environment.GetEnvironmentVariable("XDR_ALT") != null) alt = byte.Parse(Environment.GetEnvironmentVariable("XDR_ALT")); int pktSize = altSz[alt - 1];
        if (!WinUsb_SetCurrentAlternateSetting(W1, alt)) { Console.WriteLine("SetAlt failed " + Marshal.GetLastWin32Error()); return; }
        Console.WriteLine("alt={0} pktSize={1}", alt, pktSize);
        const int SLOTS = 32, PK = 48; int slotBytes = PK * pktSize;
        IntPtr buf = Marshal.AllocHGlobal(SLOTS * slotBytes); IntPtr bh;
        if (!WinUsb_RegisterIsochBuffer(W1, 0x83, buf, (uint)(SLOTS * slotBytes), out bh)) { Console.WriteLine("RegisterIsochBuffer failed " + Marshal.GetLastWin32Error()); return; }
        IntPtr[] iso = new IntPtr[SLOTS], ov = new IntPtr[SLOTS];
        for (int s = 0; s < SLOTS; s++) {
            iso[s] = Marshal.AllocHGlobal(PK * 12); ov[s] = Marshal.AllocHGlobal(32);
            for (int i = 0; i < 32; i++) Marshal.WriteByte(ov[s], i, 0);
            Marshal.WriteIntPtr(ov[s], 2 * IntPtr.Size + 8, CreateEvent(IntPtr.Zero, true, false, null));
        }
        Action<int, bool> submit = (s, cont) => {
            Marshal.WriteIntPtr(ov[s], 0, IntPtr.Zero); Marshal.WriteIntPtr(ov[s], IntPtr.Size, IntPtr.Zero);
            if (!WinUsb_ReadIsochPipeAsap(bh, (uint)(s * slotBytes), (uint)slotBytes, cont, PK, iso[s], ov[s]) && Marshal.GetLastWin32Error() != 997) Console.WriteLine("ReadIsoch failed slot " + s + " err " + Marshal.GetLastWin32Error());
        };
        for (int s = 0; s < SLOTS; s++) submit(s, s != 0);
        var frame = new System.IO.MemoryStream(); int saved = 0, skipped = 0, fid = -1, bad = 0; long t0 = Environment.TickCount;
        int cur = 0; int dbgPk = 0, dbgData = 0, dbgShown = 0;
        while (saved < nFrames && Environment.TickCount - t0 < seconds * 1000) {
            uint got2; if (!WinUsb_GetOverlappedResult(W1, ov[cur], out got2, true)) { Console.WriteLine("overlapped err {0} slot {1} firstpkt status 0x{2:x} len {3}", Marshal.GetLastWin32Error(), cur, Marshal.ReadInt32(iso[cur], 8), Marshal.ReadInt32(iso[cur], 4)); break; }
            for (int i = 0; i < PK; i++) {
                uint len = (uint)Marshal.ReadInt32(iso[cur], i * 12 + 4); int off = Marshal.ReadInt32(iso[cur], i * 12);
                dbgPk++; if (len >= 2) { dbgData++; if (dbgShown < 6) { dbgShown++; Console.WriteLine("pk len {0} st 0x{1:x} hdr {2:x2} {3:x2}", len, Marshal.ReadInt32(iso[cur], i * 12 + 8), Marshal.ReadByte(buf, cur * slotBytes + off), Marshal.ReadByte(buf, cur * slotBytes + off + 1)); } } if (len < 2) continue;
                byte[] pk = new byte[len]; Marshal.Copy(new IntPtr(buf.ToInt64() + cur * slotBytes + off), pk, 0, (int)len);
                int hl = pk[0]; if (hl < 2 || hl > len) { bad++; continue; }
                int flags = pk[1]; int f = flags & 1;
                if ((flags & 0x40) != 0) { bad++; frame.SetLength(0); continue; }
                bool done = false;
                if (fid != -1 && f != fid && frame.Length > 0) done = true;
                byte[] fr = null;
                if (done) { fr = frame.ToArray(); frame.SetLength(0); }
                fid = f; frame.Write(pk, hl, (int)len - hl);
                if (fr == null && (flags & 2) != 0) { fr = frame.ToArray(); frame.SetLength(0); }
                if (fr != null) {
                    if (FMT == 5 && fr.Length > 4) { if (skipped < SKIP) skipped++; else { saved++; using (var fs = new System.IO.FileStream(System.IO.Path.Combine(outdir, "stream.hevc"), System.IO.FileMode.Append)) fs.Write(fr, 0, fr.Length); Console.WriteLine("frame {0} {1} bytes head {2}", saved, fr.Length, Hex(fr, 8)); } } else if (fr.Length > 4 && fr[0] == 0xFF && fr[1] == 0xD8) {
                        if (skipped < SKIP) skipped++; else { string fn = System.IO.Path.Combine(outdir, "frame" + (saved++) + ".jpg"); System.IO.File.WriteAllBytes(fn, fr); Console.WriteLine("saved {0} ({1} bytes)", fn, fr.Length); }
                    }
                }
            }
            submit(cur, true); cur = (cur + 1) % SLOTS;
            if (saved >= nFrames) break;
        }
        Console.WriteLine("done: saved={0} badpackets={1} pk={2} datapk={3}", saved, bad, dbgPk, dbgData);
        WinUsb_SetCurrentAlternateSetting(W1, 0);
    }

    // ---- long-run stream statistics: nothing is kept unless a dump file is given ----
    //   stats <frameIdx> <seconds> <dumpfile|-> <dumpSeconds> <roi: on|off|keep>
    static void Stats(int frameIdx, int seconds, string dump, int dumpSeconds, string roi) {
        IntPtr W1; if (!WinUsb_GetAssociatedInterface(W, 0, out W1)) { Console.WriteLine("GetAssociatedInterface failed " + Marshal.GetLastWin32Error()); return; }
        CW = W1;
        foreach (byte q in new byte[] { 0x87, 0x82, 0x83 }) { byte[] d = new byte[48]; int rr = CtlReq(0xA1, q, 0x0001, 0x01, d); Console.WriteLine("probe {0} -> {1} {2}", q == 0x87 ? "DEF" : q == 0x82 ? "MIN" : "MAX", rr, rr > 0 ? Hex(d, rr) : ""); }
        byte[] probe = new byte[48];
        probe[0] = 1; probe[2] = (byte)FMT; probe[3] = (byte)frameIdx; BitConverter.GetBytes(333333u).CopyTo(probe, 4);
        int r = CtlSet(0x0001, 0x01, probe);
        byte[] got = new byte[48]; r = CtlGet(0x0001, 0x01, got); Console.WriteLine("probe CUR -> " + r + " " + Hex(got, Math.Max(r, 0)));
        if (r < 34) return;
        uint maxPayload = BitConverter.ToUInt32(got, 22), maxFrame = BitConverter.ToUInt32(got, 18), clock = BitConverter.ToUInt32(got, 26);
        Console.WriteLine("fmt={0} frm={1} interval={2} keyFrameRate={3} pFrameRate={4} compQuality={5} compWindow={6} delay={7} maxFrame={8} maxPayload={9} clock={10}",
            got[2], got[3], BitConverter.ToUInt32(got, 4), BitConverter.ToUInt16(got, 8), BitConverter.ToUInt16(got, 10), BitConverter.ToUInt16(got, 12), BitConverter.ToUInt16(got, 14), BitConverter.ToUInt16(got, 16), maxFrame, maxPayload, clock);
        r = CtlSet(0x0001, 0x02, got); Console.WriteLine("commit -> " + r);
        int[] altSz = FMT == 5 ? new[] { 540, 1080, 2190, 2700 } : new[] { 2190, 2700 };
        byte alt = (byte)altSz.Length; for (int ai = 0; ai < altSz.Length; ai++) if (altSz[ai] >= maxPayload) { alt = (byte)(ai + 1); break; }
        int pktSize = altSz[alt - 1];
        if (!WinUsb_SetCurrentAlternateSetting(W1, alt)) { Console.WriteLine("SetAlt failed " + Marshal.GetLastWin32Error()); return; }
        Console.WriteLine("alt={0} pktSize={1}", alt, pktSize);
        const int SLOTS = 64, PK = 32; int slotBytes = PK * pktSize;
        IntPtr buf = Marshal.AllocHGlobal(SLOTS * slotBytes); IntPtr bh;
        if (!WinUsb_RegisterIsochBuffer(W1, 0x83, buf, (uint)(SLOTS * slotBytes), out bh)) { Console.WriteLine("RegisterIsochBuffer failed " + Marshal.GetLastWin32Error()); return; }
        IntPtr[] iso = new IntPtr[SLOTS], ov = new IntPtr[SLOTS];
        for (int s = 0; s < SLOTS; s++) {
            iso[s] = Marshal.AllocHGlobal(PK * 12); ov[s] = Marshal.AllocHGlobal(32);
            for (int i = 0; i < 32; i++) Marshal.WriteByte(ov[s], i, 0);
            Marshal.WriteIntPtr(ov[s], 2 * IntPtr.Size + 8, CreateEvent(IntPtr.Zero, true, false, null));
        }
        int submitErr = 0, ovErr = 0;
        Action<int, bool> submit = (s, cont) => {
            Marshal.WriteIntPtr(ov[s], 0, IntPtr.Zero); Marshal.WriteIntPtr(ov[s], IntPtr.Size, IntPtr.Zero);
            if (!WinUsb_ReadIsochPipeAsap(bh, (uint)(s * slotBytes), (uint)slotBytes, cont, PK, iso[s], ov[s]) && Marshal.GetLastWin32Error() != 997) { submitErr++; if (submitErr <= 3) Console.WriteLine("ReadIsoch failed slot " + s + " err " + Marshal.GetLastWin32Error()); }
        };
        for (int s = 0; s < SLOTS; s++) submit(s, s != 0);
        var sw = System.Diagnostics.Stopwatch.StartNew();
        byte[] tmp = new byte[pktSize];
        var frame = new System.IO.MemoryStream(4 << 20);
        System.IO.FileStream fs = dump != "-" ? new System.IO.FileStream(dump, System.IO.FileMode.Create) : null;
        long totalBytes = 0, pk = 0, dataPk = 0, hdrOnly = 0, isoErr = 0, errFlag = 0, eof = 0, badHdr = 0;
        int frames = 0, fid = -1, emptyRun = 0, intraGapMax = 0, interGapMin = int.MaxValue, minF = int.MaxValue, maxF = 0, psFrames = 0, seiFrames = 0;
        bool frameHasData = false, roiDone = false;
        var flagsHist = new SortedDictionary<int, int>(); var hlHist = new SortedDictionary<int, int>();
        var idrIdx = new List<int>(); var idrT = new List<double>();
        double lastT = -1, minDt = 1e9, maxDt = 0; uint framePts = 0, lastPts = 0; var ptsD = new List<long>(); long minPd = long.MaxValue, maxPd = 0;
        Action finalize = () => {
            byte[] fr = frame.GetBuffer(); int n = (int)frame.Length; if (n == 0) return;
            frames++; totalBytes += n; if (n < minF) minF = n; if (n > maxF) maxF = n;
            bool idr = false, psx = false, sei = false;
            for (int i = 0; i + 3 < n; i++) if (fr[i] == 0 && fr[i + 1] == 0 && fr[i + 2] == 1) { int t = (fr[i + 3] >> 1) & 0x3f; if (t >= 16 && t <= 21) idr = true; else if (t >= 32 && t <= 34) psx = true; else if (t == 39 || t == 40) sei = true; i += 3; }
            double tn = sw.Elapsed.TotalMilliseconds;
            if (idr) { idrIdx.Add(frames); idrT.Add(tn / 1000.0); } if (psx) psFrames++; if (sei) seiFrames++;
            if (lastT >= 0) { double dt = tn - lastT; if (dt < minDt) minDt = dt; if (dt > maxDt) maxDt = dt; } lastT = tn;
            if (frames > 1) { long pd = (long)(uint)(framePts - lastPts); if (ptsD.Count < 8) ptsD.Add(pd); if (pd < minPd) minPd = pd; if (pd > maxPd) maxPd = pd; } lastPts = framePts;
            if (fs != null && sw.Elapsed.TotalSeconds < dumpSeconds) fs.Write(fr, 0, n);
            frame.SetLength(0);
        };
        int cur = 0;
        while (sw.Elapsed.TotalSeconds < seconds) {
            uint got2; if (!WinUsb_GetOverlappedResult(W1, ov[cur], out got2, true)) { ovErr++; if (ovErr <= 3) Console.WriteLine("overlapped err {0} slot {1} at t={2:f2}s", Marshal.GetLastWin32Error(), cur, sw.Elapsed.TotalSeconds); if (ovErr > 50) break; }
            else for (int i = 0; i < PK; i++) {
                int st = Marshal.ReadInt32(iso[cur], i * 12 + 8); int len = Marshal.ReadInt32(iso[cur], i * 12 + 4); int off = Marshal.ReadInt32(iso[cur], i * 12);
                pk++; if (st != 0) isoErr++;
                if (len <= 0) { emptyRun++; continue; }
                if (len > pktSize) { badHdr++; continue; }
                Marshal.Copy(new IntPtr(buf.ToInt64() + (long)cur * slotBytes + off), tmp, 0, len);
                int hl = tmp[0]; if (hl < 2 || hl > len) { badHdr++; continue; }
                int flags = tmp[1]; int c1; flagsHist.TryGetValue(flags, out c1); flagsHist[flags] = c1 + 1; hlHist.TryGetValue(hl, out c1); hlHist[hl] = c1 + 1;
                if ((flags & 0x40) != 0) errFlag++; if ((flags & 2) != 0) eof++;
                int payload = len - hl; if (payload == 0) { hdrOnly++; emptyRun++; continue; }
                dataPk++; int f = flags & 1;
                if (fid != -1 && f != fid) { if (frameHasData) { if (emptyRun < interGapMin) interGapMin = emptyRun; finalize(); } if ((flags & 4) != 0 && hl >= 6) framePts = BitConverter.ToUInt32(tmp, 2); }
                else if (frameHasData) { if (emptyRun > intraGapMax) intraGapMax = emptyRun; }
                else if ((flags & 4) != 0 && hl >= 6) framePts = BitConverter.ToUInt32(tmp, 2);
                fid = f; emptyRun = 0; frameHasData = true;
                frame.Write(tmp, hl, payload);
            }
            submit(cur, true); cur = (cur + 1) % SLOTS;
            if (roi != "keep" && !roiDone && sw.Elapsed.TotalSeconds >= 3) {
                roiDone = true; byte[] c = new byte[10]; int g = Get(0x81, 1, 0x14, c, 10);
                if (g == 10) { if (roi == "on") c[8] |= 0x20; else c[8] &= 0xDF; int w = Set(1, 0x14, c); Console.WriteLine("t={0:f2}s mid-stream ROI SET {1} -> {2}", sw.Elapsed.TotalSeconds, Hex(c, 10), w >= 0 ? "ok" : "err " + (-w)); }
                else Console.WriteLine("mid-stream ROI GET failed " + g);
            }
        }
        double el = sw.Elapsed.TotalSeconds;
        WinUsb_SetCurrentAlternateSetting(W1, 0);
        if (fs != null) fs.Close();
        Console.WriteLine("elapsed {0:f1}s frames {1} fps {2:f2} bytes {3} = {4:f1} Mbit/s frame min/avg/max {5}/{6}/{7}", el, frames, frames / el, totalBytes, totalBytes * 8 / el / 1e6, minF, frames > 0 ? totalBytes / frames : 0, maxF);
        Console.WriteLine("microframes {0} data {1} hdrOnly {2} isoErr {3} errFlag {4} eofFlag {5} badHdr {6} ovErr {7} submitErr {8}", pk, dataPk, hdrOnly, isoErr, errFlag, eof, badHdr, ovErr, submitErr);
        var sb = new System.Text.StringBuilder("flags:"); foreach (var kv in flagsHist) sb.AppendFormat(" 0x{0:x2}={1}", kv.Key, kv.Value); sb.Append("  hdrLen:"); foreach (var kv in hlHist) sb.AppendFormat(" {0}={1}", kv.Key, kv.Value); Console.WriteLine(sb.ToString());
        Console.WriteLine("gap inside a frame max {0} microframes; gap between frames min {1} microframes", intraGapMax, interGapMin == int.MaxValue ? -1 : interGapMin);
        sb = new System.Text.StringBuilder("IDR frames " + idrIdx.Count + ":"); for (int i = 0; i < idrIdx.Count && i < 30; i++) sb.AppendFormat(" #{0}@{1:f1}s", idrIdx[i], idrT[i]); Console.WriteLine(sb.ToString());
        Console.WriteLine("frames with VPS/SPS/PPS {0}, with SEI {1}; frame completion interval min/max {2:f1}/{3:f1} ms", psFrames, seiFrames, minDt, maxDt);
        sb = new System.Text.StringBuilder("PTS deltas:"); foreach (long d in ptsD) sb.Append(" " + d); sb.AppendFormat("  min/max {0}/{1}", minPd == long.MaxValue ? 0 : minPd, maxPd); Console.WriteLine(sb.ToString());
    }

    // read-only scan of a unit's controls: GET_INFO / GET_LEN and CUR/MIN/MAX/RES/DEF
    static void Scan(int unit, int maxSel) {
        string[] names = { "CUR", "MIN", "MAX", "RES", "DEF" }; byte[] reqs = { 0x81, 0x82, 0x83, 0x84, 0x87 };
        for (int sel = 1; sel <= maxSel; sel++) {
            byte[] b = new byte[4]; int ri = Get(0x86, unit, sel, b, 1); string info = ri > 0 ? "0x" + b[0].ToString("x2") : "err" + (-ri);
            byte[] l = new byte[2]; int rl = Get(0x85, unit, sel, l, 2); int len = rl >= 2 ? (l[0] | l[1] << 8) : -1;
            var sb = new System.Text.StringBuilder(); sb.AppendFormat("  unit {0} sel 0x{1:x2}: info={2} len={3}", unit, sel, info, len);
            if (len > 0 && len <= 64) for (int k = 0; k < reqs.Length; k++) { byte[] c = new byte[64]; int rc = Get(reqs[k], unit, sel, c, len); sb.AppendFormat(" {0}={1}", names[k], rc > 0 ? Hex(c, rc) : "err" + (-rc)); }
            Console.WriteLine(sb.ToString());
        }
    }

    static byte[] FromHex(string s) { var b = new byte[s.Length / 2]; for (int i = 0; i < b.Length; i++) b[i] = Convert.ToByte(s.Substring(i * 2, 2), 16); return b; }

    static SafeFileHandle H;   // must stay referenced: if the GC finalizes it, the device handle closes and all pending I/O is aborted (995)

    static void Main(string[] a) {
        var ps = Paths();
        if (a.Length == 0 || a[0] == "list") { for (int i = 0; i < ps.Count; i++) Console.WriteLine("{0}: {1}", i, ps[i]); return; }
        int idx = int.Parse(a[0]); string cmd = a.Length > 1 ? a[1] : "info";
        var h = CreateFile(ps[idx], 0xC0000000, 3, IntPtr.Zero, 3, 0x40000000, IntPtr.Zero); H = h;
        if (h.IsInvalid) { Console.WriteLine("open failed " + Marshal.GetLastWin32Error()); return; }
        if (!WinUsb_Initialize(h, out W)) { Console.WriteLine("WinUsb_Initialize failed " + Marshal.GetLastWin32Error()); return; }
        if (cmd == "info") {
            Info("CT ROI", 1, 0x14, 10); Info("CT zoom", 1, 0x0B, 2); Info("CT pantilt", 1, 0x0D, 8); Info("CT roll", 1, 0x0F, 2);
            foreach (int s in new[] { 2, 3, 4, 5, 8 }) Info("XU", 4, s, 4);
        } else if (cmd == "roi-on" || cmd == "roi-off" || cmd == "roi-oneshot") {
            byte[] c = new byte[10]; int r = Get(0x81, 1, 0x14, c, 10);
            if (r != 10) { Console.WriteLine("GET_CUR ROI failed ({0}); refusing to write", r); return; }
            Console.WriteLine("ROI before: " + Hex(c, 10));
            if (cmd == "roi-on") c[8] |= 0x20; else if (cmd == "roi-off") c[8] &= 0xDF; else c[8] |= 0x10;
            int w = Set(1, 0x14, c); Console.WriteLine("SET_CUR ROI " + Hex(c, 10) + " -> " + (w >= 0 ? "ok" : "err " + (-w)));
            byte[] d = new byte[10]; r = Get(0x81, 1, 0x14, d, 10); Console.WriteLine("ROI after:  " + (r == 10 ? Hex(d, 10) : "err"));
        } else if (cmd == "stream") {      // stream <idx> stream <frameIdx 1-4> <outdir> <n> [seconds]
            Stream(int.Parse(a[2]), a[3], int.Parse(a[4]), a.Length > 5 ? int.Parse(a[5]) : 15);
        } else if (cmd == "uget") {        // uget <unit> <sel> <len>
            byte[] b = new byte[int.Parse(a[4])]; int r = Get(0x81, int.Parse(a[2]), Convert.ToInt32(a[3], 16), b, b.Length);
            Console.WriteLine(r > 0 ? Hex(b, r) : "err " + (-r));
        } else if (cmd == "uset") {        // uset <unit> <sel> <hexbytes>
            int w = Set(int.Parse(a[2]), Convert.ToInt32(a[3], 16), FromHex(a[4])); Console.WriteLine(w >= 0 ? "ok" : "err " + (-w));
        } else if (cmd == "stats") {       // stats <frameIdx> <seconds> <dumpfile|-> <dumpSeconds> <on|off|keep>
            Stats(int.Parse(a[2]), int.Parse(a[3]), a.Length > 4 ? a[4] : "-", a.Length > 5 ? int.Parse(a[5]) : 0, a.Length > 6 ? a[6] : "keep");
        } else if (cmd == "scan") {        // scan <unit> <maxSelector>   (GET requests only)
            Scan(int.Parse(a[2]), int.Parse(a[3]));
        } else if (cmd == "reset") {
            int w = Set(4, 4, new byte[] { 1, 0 }); Console.WriteLine("XU4 reset -> " + (w >= 0 ? "ok" : "err " + (-w)));
        }
        WinUsb_Free(W);
        GC.KeepAlive(H);
    }
}







