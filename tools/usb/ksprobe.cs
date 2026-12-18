// ksprobe: read-only probe of the Studio Display camera's KS topology and XU/CT controls (GET / BASICSUPPORT only).
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

class K {
    [StructLayout(LayoutKind.Sequential)] struct SP_DEVICE_INTERFACE_DATA { public int cbSize; public Guid g; public int Flags; public IntPtr r; }
    [DllImport("setupapi.dll", SetLastError = true)] static extern IntPtr SetupDiGetClassDevs(ref Guid g, IntPtr e, IntPtr h, uint f);
    [DllImport("setupapi.dll", SetLastError = true)] static extern bool SetupDiEnumDeviceInterfaces(IntPtr s, IntPtr d, ref Guid g, uint i, ref SP_DEVICE_INTERFACE_DATA o);
    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Auto)] static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr s, ref SP_DEVICE_INTERFACE_DATA d, IntPtr det, int sz, out int req, IntPtr dev);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Auto)] static extern SafeFileHandle CreateFile(string n, uint a, uint s, IntPtr sa, uint c, uint f, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(SafeFileHandle h, uint code, byte[] inb, int inSz, byte[] outb, int outSz, out int ret, IntPtr ov);

    const uint IOCTL_KS_PROPERTY = 0x002F0003;
    static Guid TOPOLOGY = new Guid("720D4AC0-7533-11D0-A5D6-28DB04C10000");
    static Guid CAMCTL = new Guid("C6E13360-30AC-11D0-A18C-00A0C9118956");
    static Guid XU = new Guid("e93a4108-46af-db45-3750-94e9e0608a81");

    static List<string> Paths(Guid cat) {
        var l = new List<string>(); Guid g = cat;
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

    // KSP_NODE: Guid Set; uint Id; uint Flags; uint NodeId; uint Reserved  (32 bytes)
    static byte[] Req(Guid set, uint id, uint flags, int node) {
        byte[] b = new byte[32]; set.ToByteArray().CopyTo(b, 0);
        BitConverter.GetBytes(id).CopyTo(b, 16); BitConverter.GetBytes(flags).CopyTo(b, 20);
        if (node >= 0) BitConverter.GetBytes((uint)node).CopyTo(b, 24);
        return b;
    }
    static string Hex(byte[] b, int n) { var s = new System.Text.StringBuilder(); for (int i = 0; i < n; i++) s.AppendFormat("{0:x2}", b[i]); return s.ToString(); }

    static void Main(string[] args) {
        Guid cat = new Guid("65E8773D-8F56-11D0-A3B9-00A0C9223196"); // KSCATEGORY_CAPTURE
        foreach (var p in Paths(cat)) {
            if (p.IndexOf("vid_05ac&pid_1116", StringComparison.OrdinalIgnoreCase) < 0) continue;
            Console.WriteLine("FILTER " + p);
            var h = CreateFile(p, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
            if (h.IsInvalid) { Console.WriteLine("  open failed " + Marshal.GetLastWin32Error()); continue; }
            int ret;
            byte[] o = new byte[4096];
            var r = Req(TOPOLOGY, 1, 1, -1); // KSPROPERTY_TOPOLOGY_NODES, GET
            if (!DeviceIoControl(h, IOCTL_KS_PROPERTY, r, 24, o, o.Length, out ret, IntPtr.Zero)) { Console.WriteLine("  nodes ioctl fail " + Marshal.GetLastWin32Error()); continue; }
            // KSMULTIPLE_ITEM {ULONG Size; ULONG Count} then GUIDs
            int cnt = BitConverter.ToInt32(o, 4);
            var nodeGuids = new List<Guid>();
            for (int i = 0; i < cnt; i++) { var g = new byte[16]; Array.Copy(o, 8 + 16 * i, g, 0, 16); nodeGuids.Add(new Guid(g)); Console.WriteLine("  node {0}: {1}", i, nodeGuids[i]); }
            for (int n = 0; n < cnt; n++) {
                string t = nodeGuids[n].ToString().ToUpper();
                if (t.StartsWith("941C7AC0")) { // DEV_SPECIFIC = extension unit
                    for (uint sel = 1; sel <= 12; sel++) {
                        byte[] bo = new byte[4096]; int e1 = 0, e2 = 0, r1 = 0, r2 = 0;
                        bool ok = DeviceIoControl(h, IOCTL_KS_PROPERTY, Req(XU, sel, 0x200 | 0x10000000, n), 32, bo, bo.Length, out r1, IntPtr.Zero); if (!ok) e1 = Marshal.GetLastWin32Error();
                        byte[] go = new byte[4096];
                        bool ok2 = DeviceIoControl(h, IOCTL_KS_PROPERTY, Req(XU, sel, 1 | 0x10000000, n), 32, go, go.Length, out r2, IntPtr.Zero); if (!ok2) e2 = Marshal.GetLastWin32Error();
                        if (!ok && e1 == 1168 && !ok2 && e2 == 1168) continue;
                        Console.WriteLine("    XU node {0} sel {1}: BASIC {2} | GET {3}", n, sel,
                            ok ? "ok " + Hex(bo, Math.Min(r1, 40)) : "err " + e1 + " ret=" + r1,
                            ok2 ? "len=" + r2 + " " + Hex(go, Math.Min(r2, 40)) : "err " + e2 + " ret=" + r2);
                    }
                } else {
                    // camera terminal / processing unit: try standard camera control ids 0..20 and extended ids
                    foreach (var setg in new Guid[] { CAMCTL, new Guid("1CB79112-C0D2-4213-9CA6-CD4FDB927972") }) {
                        for (uint id = 0; id <= 60; id++) {
                            byte[] bo = new byte[4096]; int r1;
                            bool ok = DeviceIoControl(h, IOCTL_KS_PROPERTY, Req(setg, id, 0x200 | 0x10000000, n), 32, bo, bo.Length, out r1, IntPtr.Zero);
                            if (ok) {
                                byte[] go = new byte[4096]; int r2;
                                bool ok2 = DeviceIoControl(h, IOCTL_KS_PROPERTY, Req(setg, id, 1 | 0x10000000, n), 32, go, go.Length, out r2, IntPtr.Zero);
                                Console.WriteLine("    node {0} set {1} id {2}: BASIC ok {3} | GET {4}", n, setg.ToString().Substring(0, 8), id, Hex(bo, Math.Min(r1, 24)), ok2 ? Hex(go, Math.Min(r2, 40)) : "err " + Marshal.GetLastWin32Error());
                            }
                        }
                    }
                }
            }
            h.Close();
        }
    }
}
