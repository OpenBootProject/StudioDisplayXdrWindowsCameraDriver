// usbdesc: dump all configuration descriptors of USB devices (default VID 05AC PID 1116) via hub IOCTLs.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

class P {
    static Guid GUID_HUB = new Guid("f18a0e88-c30c-11d0-8815-00a0c906bed8");
    const uint DIGCF_PRESENT = 2, DIGCF_DEVICEINTERFACE = 0x10;
    [StructLayout(LayoutKind.Sequential)] struct SP_DEVICE_INTERFACE_DATA { public int cbSize; public Guid g; public int Flags; public IntPtr r; }
    [DllImport("setupapi.dll", SetLastError = true)] static extern IntPtr SetupDiGetClassDevs(ref Guid g, IntPtr e, IntPtr h, uint f);
    [DllImport("setupapi.dll", SetLastError = true)] static extern bool SetupDiEnumDeviceInterfaces(IntPtr s, IntPtr d, ref Guid g, uint i, ref SP_DEVICE_INTERFACE_DATA o);
    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Auto)] static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr s, ref SP_DEVICE_INTERFACE_DATA d, IntPtr det, int sz, out int req, IntPtr dev);
    [DllImport("setupapi.dll")] static extern bool SetupDiDestroyDeviceInfoList(IntPtr s);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Auto)] static extern SafeFileHandle CreateFile(string n, uint a, uint s, IntPtr sa, uint c, uint f, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(SafeFileHandle h, uint code, byte[] inb, int inSz, byte[] outb, int outSz, out int ret, IntPtr ov);

    const uint IOCTL_GET_NODE_INFO = 0x220408;
    const uint IOCTL_GET_NODE_CONN_INFO_EX = 0x220448;
    const uint IOCTL_GET_DESC_FROM_NODE = 0x220410;

    static List<string> HubPaths() {
        var l = new List<string>(); Guid g = GUID_HUB;
        IntPtr s = SetupDiGetClassDevs(ref g, IntPtr.Zero, IntPtr.Zero, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        for (uint i = 0; ; i++) {
            var d = new SP_DEVICE_INTERFACE_DATA(); d.cbSize = Marshal.SizeOf(d);
            if (!SetupDiEnumDeviceInterfaces(s, IntPtr.Zero, ref g, i, ref d)) break;
            int req; SetupDiGetDeviceInterfaceDetail(s, ref d, IntPtr.Zero, 0, out req, IntPtr.Zero);
            IntPtr buf = Marshal.AllocHGlobal(req);
            Marshal.WriteInt32(buf, IntPtr.Size == 8 ? 8 : 6);
            if (SetupDiGetDeviceInterfaceDetail(s, ref d, buf, req, out req, IntPtr.Zero))
                l.Add(Marshal.PtrToStringAuto(new IntPtr(buf.ToInt64() + 4)));
            Marshal.FreeHGlobal(buf);
        }
        SetupDiDestroyDeviceInfoList(s); return l;
    }

    static void Main(string[] a) {
        int vid = 0x05AC, pid = 0x1116; int[] raw = null; if (a.Length >= 6 && a[0] == "raw") { raw = new int[5]; for (int q = 0; q < 5; q++) raw[q] = Convert.ToInt32(a[1 + q], 16); a = new string[0]; }
        if (a.Length >= 2) { vid = Convert.ToInt32(a[0], 16); pid = Convert.ToInt32(a[1], 16); }
        foreach (var path in HubPaths()) {
            var h = CreateFile(path, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
            if (h.IsInvalid) continue;
            byte[] ni = new byte[76]; int ret;
            if (!DeviceIoControl(h, IOCTL_GET_NODE_INFO, ni, ni.Length, ni, ni.Length, out ret, IntPtr.Zero)) { h.Close(); continue; }
            int ports = ni[6]; // USB_HUB_INFORMATION.HubDescriptor.bNumberOfPorts (type 0 = hub)
            for (int p = 1; p <= ports; p++) {
                byte[] ci = new byte[4 + 18 + 4 + 2 + 4 + 4 + 4 + 4 + 30 * 40 + 64];
                BitConverter.GetBytes(p).CopyTo(ci, 0);
                if (!DeviceIoControl(h, IOCTL_GET_NODE_CONN_INFO_EX, ci, ci.Length, ci, ci.Length, out ret, IntPtr.Zero)) continue;
                // USB_NODE_CONNECTION_INFORMATION_EX: ConnectionIndex(4) DeviceDescriptor(18) CurrentConfig(1) Speed(1) IsHub(1) NumOpenPipes(4)...
                int v = BitConverter.ToUInt16(ci, 4 + 8), pr = BitConverter.ToUInt16(ci, 4 + 10);
                if (ci[4] != 18 || v != vid || pr != pid) continue;
                Console.WriteLine("### hub={0} port={1} VID={2:X4} PID={3:X4} bcdDevice={4:X4} numCfg={5} currentCfg={6}",
                    path, p, v, pr, BitConverter.ToUInt16(ci, 4 + 12), ci[4 + 17], ci[4 + 18]);
                if (raw != null) { byte[] rr = new byte[12 + 256]; BitConverter.GetBytes(p).CopyTo(rr, 0); rr[4] = (byte)raw[0]; rr[5] = (byte)raw[1]; rr[6] = (byte)(raw[2] & 255); rr[7] = (byte)(raw[2] >> 8); rr[8] = (byte)(raw[3] & 255); rr[9] = (byte)(raw[3] >> 8); rr[10] = (byte)(raw[4] & 255); rr[11] = (byte)(raw[4] >> 8); bool okr = DeviceIoControl(h, IOCTL_GET_DESC_FROM_NODE, rr, rr.Length, rr, rr.Length, out ret, IntPtr.Zero); Console.WriteLine("RAW result ok={0} err={1} ret={2}", okr, okr ? 0 : Marshal.GetLastWin32Error(), ret); if (okr) { var sb2 = new StringBuilder(); for (int i = 0; i < ret - 12 && i < 64; i++) sb2.AppendFormat("{0:x2}", rr[12 + i]); Console.WriteLine(sb2); } continue; } for (int cfg = 0; cfg < ci[4 + 17]; cfg++) {
                    byte[] rq = new byte[12 + 9 + 4096];
                    BitConverter.GetBytes(p).CopyTo(rq, 0);
                    rq[4] = 0x80; rq[5] = 6; rq[6] = (byte)cfg; rq[7] = 2; // bmRequest, bRequest=GET_DESCRIPTOR, wValue=(2<<8)|cfg
                    rq[10] = 0x00; rq[11] = 0x10;                          // wLength = 4096
                    if (!DeviceIoControl(h, IOCTL_GET_DESC_FROM_NODE, rq, rq.Length, rq, rq.Length, out ret, IntPtr.Zero)) { Console.WriteLine("cfg {0}: ioctl fail {1}", cfg, Marshal.GetLastWin32Error()); continue; }
                    int tot = BitConverter.ToUInt16(rq, 12 + 2);
                    var sb = new StringBuilder();
                    for (int i = 0; i < tot; i++) sb.AppendFormat("{0:x2}", rq[12 + i]);
                    Console.WriteLine("CFG{0} len={1}\n{2}", cfg, tot, sb);
                }
            }
            h.Close();
        }
    }
}

