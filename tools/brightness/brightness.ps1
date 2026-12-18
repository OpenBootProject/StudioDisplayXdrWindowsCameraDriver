param([string]$op='get',[int]$val=0)
Add-Type -TypeDefinition @'
using System;using System.Runtime.InteropServices;using System.Text;using Microsoft.Win32.SafeHandles;
public static class H{
 [StructLayout(LayoutKind.Sequential)] public struct GUID{public uint a;public ushort b,c;[MarshalAs(UnmanagedType.ByValArray,SizeConst=8)]public byte[] d;}
 [StructLayout(LayoutKind.Sequential)] public struct SPDID{public int cb;public GUID g;public int f;public IntPtr r;}
 [StructLayout(LayoutKind.Sequential)] public struct CAPS{public ushort Usage,UsagePage,InLen,OutLen,FeatLen;[MarshalAs(UnmanagedType.ByValArray,SizeConst=17)]public ushort[] r;public ushort NLC,NIB,NIV,NID,NOB,NOV,NOD,NFB,NFV,NFD;}
 [DllImport("hid.dll")] public static extern void HidD_GetHidGuid(out GUID g);
 [DllImport("setupapi.dll")] public static extern IntPtr SetupDiGetClassDevs(ref GUID g,IntPtr e,IntPtr h,int f);
 [DllImport("setupapi.dll")] public static extern bool SetupDiEnumDeviceInterfaces(IntPtr s,IntPtr d,ref GUID g,int i,ref SPDID o);
 [DllImport("setupapi.dll",CharSet=CharSet.Auto)] public static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr s,ref SPDID d,IntPtr o,int n,out int req,IntPtr dd);
 [DllImport("setupapi.dll",CharSet=CharSet.Auto)] public static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr s,ref SPDID d,IntPtr o,int n,IntPtr req,IntPtr dd);
 [DllImport("kernel32.dll",CharSet=CharSet.Auto,SetLastError=true)] public static extern SafeFileHandle CreateFile(string n,uint a,uint s,IntPtr sa,uint c,uint f,IntPtr t);
 [DllImport("hid.dll")] public static extern bool HidD_GetPreparsedData(SafeFileHandle h,out IntPtr p);
 [DllImport("hid.dll")] public static extern bool HidD_FreePreparsedData(IntPtr p);
 [DllImport("hid.dll")] public static extern int HidP_GetCaps(IntPtr p,out CAPS c);
 [DllImport("hid.dll")] public static extern bool HidD_GetFeature(SafeFileHandle h,byte[] b,int n);
  [DllImport("hid.dll")] public static extern bool HidD_SetFeature(SafeFileHandle h,byte[] b,int n);
 public static string Run(string op,int val){
  var sb=new StringBuilder(); GUID g; HidD_GetHidGuid(out g);
  IntPtr s=SetupDiGetClassDevs(ref g,IntPtr.Zero,IntPtr.Zero,0x12); int n=0;
  for(int i=0;;i++){ var d=new SPDID(); d.cb=Marshal.SizeOf(typeof(SPDID)); if(!SetupDiEnumDeviceInterfaces(s,IntPtr.Zero,ref g,i,ref d))break;
   int req; SetupDiGetDeviceInterfaceDetail(s,ref d,IntPtr.Zero,0,out req,IntPtr.Zero);
   IntPtr buf=Marshal.AllocHGlobal(req); Marshal.WriteInt32(buf,IntPtr.Size==8?8:6);
   if(!SetupDiGetDeviceInterfaceDetail(s,ref d,buf,req,IntPtr.Zero,IntPtr.Zero)){Marshal.FreeHGlobal(buf);continue;}
   string path=Marshal.PtrToStringAuto(new IntPtr(buf.ToInt64()+4)); Marshal.FreeHGlobal(buf);
   if(path.IndexOf("vid_05ac&pid_1116&mi_0e&col01",StringComparison.OrdinalIgnoreCase)<0)continue;
   var h=CreateFile(path,0xC0000000,3,IntPtr.Zero,3,0,IntPtr.Zero); n++;
   if(h.IsInvalid){sb.AppendLine("display "+n+": open failed "+Marshal.GetLastWin32Error());continue;}
   var b=new byte[7]; b[0]=1;
   if(op=="set"){ b[1]=(byte)val;b[2]=(byte)(val>>8);b[3]=(byte)(val>>16);b[4]=(byte)(val>>24); sb.AppendLine("display "+n+": set "+val+" -> "+HidD_SetFeature(h,b,7)); b=new byte[7]; b[0]=1; }
   bool ok=HidD_GetFeature(h,b,7); sb.AppendLine("display "+n+": brightness "+(ok?(b[1]|(b[2]<<8)|(b[3]<<16)|(b[4]<<24)).ToString():"read fail")+" (400..60000)");
   h.Close(); }
  return sb.ToString(); } }
'@
[H]::Run($op,$val)
