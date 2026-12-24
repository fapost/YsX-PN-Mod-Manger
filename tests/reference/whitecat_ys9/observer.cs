using System;
using System.Text;
using System.Runtime.InteropServices;
public class YsxObserver:IDisposable {
 [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint rights,bool inherit,int pid);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
 [DllImport("kernel32.dll")] static extern bool ReadProcessMemory(IntPtr h,IntPtr addr,byte[] b,IntPtr size,out IntPtr read);
 IntPtr proc; long module; byte[] b=new byte[96]; string last=""; int frames;
 public YsxObserver(int pid,long image){proc=OpenProcess(0x10,false,pid);module=image;}
 public void Dispose(){if(proc!=IntPtr.Zero)CloseHandle(proc);proc=IntPtr.Zero;}
 bool Read(long p,int n){IntPtr r;return p>65535 && ReadProcessMemory(proc,(IntPtr)p,b,(IntPtr)n,out r)&&r.ToInt64()==n;}
 long P(long p){return Read(p,8)?BitConverter.ToInt64(b,0):0;}
 float F(long p){return Read(p,4)?BitConverter.ToSingle(b,0):float.NaN;}
 public string Sample(){
   long gp=P(module+0xd2a0e8),a=P(gp+0x20140);
   if(a==0||P(a)!=module+0xb36960)return null;
   long name=P(P(P(a+0x1258))+8);
   if(!Read(name,80))return null;
   int len=Array.IndexOf(b,(byte)0,0,80);if(len<1)return null;
   string ani=Encoding.ASCII.GetString(b,0,len);
   float parry=F(gp+0x2432c),guard=F(gp+0x24330),hp=F(P(a+0x15f0)+0x14);
   string key=a+" "+ani+" "+hp+" "+(parry>0)+" "+(guard>0);
   if(last==key && ++frames<12)return null;
   frames=0;last=key;
   return string.Format("LIVE {0} HP={1:F1} parry={2:F3} guard={3:F3} xyz=({4:F2},{5:F2},{6:F2})",ani,hp,parry,guard,F(a+0xa0),F(a+0xa4),F(a+0xa8));
 }
}
