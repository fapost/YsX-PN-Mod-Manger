using System;
using System.IO;
using System.Linq;
using System.Text;
class ShareTest {
    static void Assert(bool ok){if(!ok)throw new Exception("test failed");}
    static void Reject(Action test){
        try{test();}catch(InvalidDataException){return;}
        throw new Exception("unexpected acceptance");
    }
    [STAThread] static void Main(string[] args){
        using(var form=new ShareWindow()){Assert(form.Controls.Count>=9);}
        string saves=ShareWindow.GameFolder(),mod=args[0];
        string tmp=Path.Combine(Path.GetTempPath(),Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(tmp);
        string scratch=Path.Combine(tmp,"mod"), target=Path.Combine(tmp,"slots");
        Directory.CreateDirectory(Path.Combine(scratch,"mods"));
        try{
            if(args.Length>1){
                string dir=Path.Combine(scratch,"mods","alpha");
                Directory.CreateDirectory(dir);
                Directory.CreateDirectory(Path.Combine(scratch,"config"));
                File.WriteAllText(Path.Combine(dir,"mod.ini"),"save_uuid=uuid-a\nversion=2\n");
                string registry=Path.Combine(scratch,"config","registration.ini");
                File.WriteAllText(registry,"alpha/item.a=1801\n");
                var source=SavePackage.Capture(args[1],scratch);
                string file=Path.Combine(tmp,"test.ysxsave");
                source.Export(file);
                var pkg=SavePackage.Open(file,scratch);
                Assert(pkg.Report.Contains("1800 → 1801") && pkg.Report.Contains("版本不同"));
                File.WriteAllText(registry,"");
                Reject(()=>SavePackage.Open(file,scratch));
                File.WriteAllText(registry,"alpha/item.a=1801\n");
                File.WriteAllText(Path.Combine(dir,"mod.ini"),"save_uuid=other\n");
                Reject(()=>SavePackage.Open(file,scratch));
                Console.WriteLine("PASS mapped import preview, version change, missing ID, UUID conflict");
            }
            int count=0,sidecars=0;
            foreach(string dir in Directory.GetDirectories(saves,"save???")){
                var pkg=SavePackage.Capture(dir,mod);
                var file=Path.Combine(tmp,pkg.Slot+".ysxsave");
                pkg.Export(file);
                var incoming=SavePackage.Open(file,mod);
                Assert(incoming.Pack().SequenceEqual(pkg.Pack()));
                count++;
                if(pkg.Data[3].Length!=0)sidecars++;
                string slot="save"+count.ToString("000");
                incoming.Install(target,scratch,slot);
                var check=SavePackage.Capture(Path.Combine(target,slot),scratch);
                Assert(check.Data[0].SequenceEqual(pkg.Data[0]) && check.Data[3].Length==pkg.Data[3].Length);
                Reject(()=>incoming.Install(target,scratch,slot));
                Reject(()=>incoming.Install(target,scratch,"../test"));
                var bytes=File.ReadAllBytes(file);
                bytes[30]^=1;
                File.WriteAllBytes(file,bytes);
                Reject(()=>SavePackage.Open(file,mod));
            }
            Console.WriteLine("PASS {0} read-only source slots, {1} paired sidecars, temp round trips, occupied slots, paths and corruption",count,sidecars);
        }finally{Directory.Delete(tmp,true);}
    }
}
