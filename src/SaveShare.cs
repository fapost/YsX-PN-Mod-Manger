using System;
using System.IO;
using System.Text;
using System.Security.Cryptography;
using System.Linq;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;
using System.Runtime.Serialization.Json;
using System.Drawing;
using System.Windows.Forms;

[DataContract]
class Detail {
    [DataMember] public string title="", subtitle="", detail="";
}

class SavePackage {
    const int Max = 24 * 1024 * 1024;
    static readonly UTF8Encoding Utf = new UTF8Encoding(false,true);
    static readonly string[] Files = {"user.dat","detail.json","icon0.png"};
    static readonly int[] Limits = {1048576,65536,4194304,16777216};
    [DllImport("libzstd.dll", CallingConvention=CallingConvention.Cdecl)]
    static extern UIntPtr ZSTD_decompress(byte[] output,UIntPtr length,byte[] source,UIntPtr size);
    public string Slot, Summary, Report;
    string Dependencies="";
    public byte[][] Data = new byte[4][];
    public static void Check(bool ok,string msg) { if(!ok) throw new InvalidDataException(msg); }
    static byte[] Read(string path,int limit) {
        using(var stream=File.OpenRead(path)) {
            Check(stream.Length>0 && stream.Length<=limit,"文件大小异常  "+Path.GetFileName(path));
            using(var reader=new BinaryReader(stream)) return reader.ReadBytes((int)stream.Length);
        }
    }
    static byte[] Digest(byte[] data) {
        using(var sha=SHA256.Create())return sha.ComputeHash(data);
    }
    static string Hex(byte[] data) {return BitConverter.ToString(Digest(data)).Replace("-","").ToLowerInvariant();}
    static string Hash(string text) {return Hex(Utf.GetBytes(text));}
    static string Unhex(string s) {
        Check(s.Length<=400 && s.Length%2==0,"清单编码异常");
        var b=new byte[s.Length/2];
        for(int i=0;i<b.Length;i++) b[i]=Convert.ToByte(s.Substring(i*2,2),16);
        return Utf.GetString(b);
    }
    public static Detail Describe(byte[] bytes) {
        var d=(Detail)new DataContractJsonSerializer(typeof(Detail)).ReadObject(new MemoryStream(bytes));
        Check(d!=null && !String.IsNullOrEmpty(d.title) && d.title.Length<=512 && d.detail!=null &&
              d.detail.Length<=4096 && d.subtitle!=null && d.subtitle.Length<=512,"存档说明异常");
        return d;
    }
    public static string Label(string dir) {
        var d=Describe(Read(Path.Combine(dir,Files[1]),Limits[1]));
        return Path.GetFileName(dir)+"    "+d.title+"    "+d.subtitle;
    }
    public static SavePackage Capture(string dir,string mod) {
        var pkg=new SavePackage { Slot=Path.GetFileName(dir) };
        for(int i=0;i<3;i++) pkg.Data[i]=Read(Path.Combine(dir,Files[i]),Limits[i]);
        string side=Path.Combine(mod,"saves",pkg.Slot,Hex(pkg.Data[0])+".modsave");
        pkg.Data[3]=File.Exists(side)?Read(side,Limits[3]):new byte[0];
        Check(pkg.Data[0].SequenceEqual(Read(Path.Combine(dir,Files[0]),Limits[0])),"存档正在变化，请稍后再试");
        pkg.Validate(mod,false);
        return pkg;
    }
    public byte[] Pack() {
        using(var buffer=new MemoryStream()) using(var output=new BinaryWriter(buffer)) {
            output.Write(Utf.GetBytes("YSXSHR01"+Slot));
            foreach(byte[] bytes in Data) {output.Write(bytes.Length);output.Write(bytes);}
            byte[] metadata=Utf.GetBytes(Dependencies);
            Check(metadata.Length<=65536,"依赖清单过大");
            output.Write(metadata.Length);
            output.Write(metadata);
            output.Write(Digest(buffer.ToArray()));
            return buffer.ToArray();
        }
    }
    public static SavePackage Open(string path,string mod) {
        var pkg=new SavePackage();
        byte[] raw=Read(path,Max);
        Check(raw.Length>63,"分享包不完整");
        int end=raw.Length-32;
        Check(Digest(raw.Take(end).ToArray()).SequenceEqual(raw.Skip(end)),"分享包校验失败");
        using(var input=new BinaryReader(new MemoryStream(raw,0,end))) {
            Check(Utf.GetString(input.ReadBytes(8))=="YSXSHR01","不支持的分享包版本");
            pkg.Slot=Utf.GetString(input.ReadBytes(7));
            for(int i=0;i<4;i++) {
                int size=input.ReadInt32();
                Check(size>=0 && size<=Limits[i] && size<=end-input.BaseStream.Position,"分享包长度错误");
                pkg.Data[i]=input.ReadBytes(size);
            }
            int meta=input.ReadInt32();
            Check(meta>=0 && meta<=65536 && meta==end-input.BaseStream.Position,"依赖清单长度错误");
            pkg.Dependencies=Utf.GetString(input.ReadBytes(meta));
            Check(input.BaseStream.Position==end,"分享包存在额外内容");
        }
        pkg.Validate(mod,true);
        return pkg;
    }
    static bool Custom(uint id) {
        return id>=1800 && id<=1999 && !(id>=1850&&id<=1853) && !(id>=1860&&id<=1864) && !(id>=1901&&id<=1904);
    }
    static Dictionary<string,string> Ini(string path) {
        var lines=new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase);
        if(File.Exists(path))foreach(string line in File.ReadLines(path)){
            int i=line.IndexOf('=');
            if(i>0) lines[line.Substring(0,i).Trim()]=line.Substring(i+1).Trim();
        }
        return lines;
    }
    static string Get(Dictionary<string,string> values,string key) {
        string val;
        return values.TryGetValue(key,out val)?val:"";
    }
    static string VerifiedBody(byte[] data,string slot,string digest) {
        if(data.Length==0)return "";
        string text=Utf.GetString(data);
        string header="YSXMOD1 "+slot+" "+digest+"\n";
        Check(text.StartsWith(header,StringComparison.Ordinal)&&text.EndsWith("\n")&&text.Length>=header.Length+65,
            "扩展存档与游戏存档不匹配");
        string body=text.Substring(0,text.Length-65);
        Check(Hash(body)==text.Substring(text.Length-65,64),"扩展存档校验失败");
        return body.Substring(header.Length);
    }
    static bool ValidSlot(string s) {
        return s.Length==7 && s.StartsWith("save",StringComparison.Ordinal) && s.Skip(4).All(c=>c>='0' && c<='9');
    }
    void Validate(string mod,bool importing) {
        Check(ValidSlot(Slot),"槽位无效");
        var desc=Describe(Data[1]);
        Summary=Slot+"    "+desc.title+"\n"+desc.subtitle;
        Check(Data[2].Length>=32 && BitConverter.ToUInt32(Data[2],0)==0x474e5089 &&
              BitConverter.ToUInt32(Data[2],4)==0x0a1a0a0d,"缩略图格式异常");
        string side=VerifiedBody(Data[3],Slot,Hex(Data[0]));
        byte[] buf=new byte[0x78008];
        Check(ZSTD_decompress(buf,(UIntPtr)buf.Length,Data[0],(UIntPtr)Data[0].Length).ToUInt64()==(ulong)buf.Length,
              "游戏存档解压失败");
        Func<int,uint> u=i=>BitConverter.ToUInt32(buf,i);
        Check(u(0)==5 && u(8)==0x14e40ea3,"不支持的游戏存档版本");
        var inventory=new HashSet<uint>();
        int p=8;
        for(int i=0;i<31;i++){
            Check(p<=buf.Length-8 && u(p)!=0 && u(p+4)<=buf.Length-p-8,"存档结构错误");
            int size=(int)u(p+4);
            p+=8;
            if(i==4){
                Check(u(p-8)==0x13aae44e && size>=16 && u(p)==size-4 && u(p+4)==0xd11d204a &&
                      u(p+8)==0x40000000 && size==16+12L*u(p+12),"未知的背包结构");
                uint last=0;
                for(int j=p+16;j<p+size;j+=12){
                    uint id=u(j);
                    Check(id>last,"背包编号重复或顺序错误");
                    last=id;
                    if(Custom(id))inventory.Add(id);
                }
            }
            p+=size;
        }
        Check(p<=buf.Length-8 && u(p)==0 && u(p+4)==0,"存档结束标记错误");
        p+=8;
        string body=side;
        if(buf.Skip(p).Any(x=>x!=0)){
            Check(p<=buf.Length-76,"存档扩展损坏");
            string sig=Utf.GetString(buf,p,8);
            uint length=u(p+8);
            Check(length<=65536 && length<=buf.Length-p-76 && !buf.Skip(p+76+(int)length).Any(x=>x!=0),"存档扩展长度异常");
            if(sig=="YSXPNM01"){
                body=Utf.GetString(buf,p+76,(int)length);
                Check(Data[3].Length==0 || side==body,"内嵌与外置数据冲突");
            }else Check(sig=="YSXPNB01" && length==0 && Data[3].Length!=0,"缺少对应的外置扩展存档");
            Check(Hash(body)==Utf.GetString(buf,p+12,64),"存档扩展摘要错误");
        }
        Check(body.Length==0 || body.EndsWith("\n"),"扩展记录截断");
        var manifest=new Dictionary<string,string>();
        var mapping=new Dictionary<uint,string>();
        var seen=new HashSet<string>();
        var owners=new HashSet<string>();
        foreach(string line in body.Split(new[]{'\n'},StringSplitOptions.RemoveEmptyEntries)){
            int eq=line.IndexOf('=');
            long value=0;
            Check(eq>0 && seen.Add(line.Substring(0,eq)) && Int64.TryParse(line.Substring(eq+1),out value),"扩展键重复或无效");
            string key=line.Substring(0,eq);
            if(key.StartsWith("@manifest/")){
                var a=key.Substring(10).Split(':');
                Check(a.Length==3 && a[1].Length==1 && value==1,"模组清单格式无效");
                owners.Add(a[0]);
                manifest.Add(a[0]+":"+a[1],Unhex(a[2]));
            }else if(key.StartsWith("@itemids/")){
                string sym=key.Substring(9);
                Check(sym.Contains(":item.") && value>=1800 && value<=1999 && Custom((uint)value),"道具映射异常");
                mapping.Add((uint)value,sym);
            }
        }
        Check(inventory.All(id=>mapping.ContainsKey(id)),"旧档含未记录来源的自定义道具。请先在原环境另存到新槽。");
        var report=new StringBuilder();
        var enabled=Ini(Path.Combine(mod,"mods.cfg"));
        var registry=Ini(Path.Combine(mod,"config","registration.ini"));
        var dirs=new Dictionary<string,string>();
        foreach(string dir in Directory.GetDirectories(Path.Combine(mod,"mods")))dirs[Path.GetFileName(dir).ToLowerInvariant()]=dir;
        var ready=new HashSet<string>();
        var dependencies=new SortedSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach(string owner in owners){
            string version=Get(manifest,owner+":v"),uuid=Get(manifest,owner+":u");
            string status="";
            if(!dirs.ContainsKey(owner))status="缺少模组";
            else {
                var meta=Ini(Path.Combine(dirs[owner],"mod.ini"));
                if(!importing)foreach(string dep in Get(meta,"requires").Split(',')){
                    string key=dep.Trim().ToLowerInvariant();
                    if(key.Length>0 && key.Length<=96 && key.All(c=>Char.IsLetterOrDigit(c)||"._-".Contains(c)))
                        dependencies.Add(key);
                }
                if(uuid!="" && Get(meta,"save_uuid")!=uuid)status="UUID 不匹配";
                else if(Get(enabled,owner)=="0" || (Get(enabled,owner)=="" && Get(meta,"default_enabled")=="0"))status="未启用";
                else {
                    if(uuid!="")ready.Add(owner);
                    status=Get(meta,"version")==version?"匹配":"版本不同，本机 "+Get(meta,"version");
                }
            }
            report.AppendLine(owner+"  "+version+"    "+status);
            if(importing && Get(manifest,owner+":m")!="" && !ready.Contains(owner))
                throw new InvalidDataException(owner+" 当前地图需要此模组    "+status);
        }
        if(!importing)Dependencies=String.Join("\n",dependencies);
        foreach(string dep in Dependencies.Split(new[]{'\n'},StringSplitOptions.RemoveEmptyEntries)){
            Check(dep.Length<=96 && dep.All(c=>Char.IsLetterOrDigit(c)||"._-".Contains(c)),"依赖标识异常");
            bool present=dirs.ContainsKey(dep) || Directory.Exists(Path.Combine(mod,"core_mod")) && Directory.GetDirectories(Path.Combine(mod,"core_mod"))
                .Any(d=>String.Equals(Path.GetFileName(d),dep,StringComparison.OrdinalIgnoreCase));
            report.AppendLine("导出时依赖  "+dep+(!present?"  未安装":Get(enabled,dep)=="0"?"  未启用":""));
        }
        var targets=new HashSet<uint>();
        foreach(var pair in mapping){
            string key=pair.Value.Replace(':','/');
            string owner=key.Split('/')[0];
            uint id=0;
            bool ok=ready.Contains(owner) && UInt32.TryParse(Get(registry,key),out id) && Custom(id) && targets.Add(id);
            bool used=inventory.Contains(pair.Key);
            report.AppendLine(key+"    "+pair.Key+" → "+(ok?id.ToString():"未匹配")+(used?"   背包持有":""));
            if(importing && used && !ok)throw new InvalidDataException("背包道具无法适配，请检查模组、UUID 和登记表\n"+report);
        }
        if(mapping.Count==0)report.AppendLine("无数字映射，背包未检测到需要转换的自定义编号。");
        if(owners.Count==0)report.AppendLine("无历史模组清单，无法确认旧档依赖。");
        Report=report.ToString();
    }
    public void Export(string path) {
        Check(Path.GetExtension(path).Equals(".ysxsave",StringComparison.OrdinalIgnoreCase),"请选择 .ysxsave 文件");
        string tmp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
        try {File.WriteAllBytes(tmp,Pack()); File.Move(tmp,path);}
        finally {if(File.Exists(tmp))File.Delete(tmp);}
    }
    public static bool Free(string saves,string mod,string slot) {
        return ValidSlot(slot) && String.CompareOrdinal(slot,"save001")>=0 && String.CompareOrdinal(slot,"save224")<=0 &&
            !Directory.Exists(Path.Combine(saves,slot)) && !Directory.Exists(Path.Combine(mod,"saves",slot));
    }
    public void Install(string saves,string mod,string target) {
        Validate(mod,true);
        Check(Free(saves,mod,target),"请选用空槽，不覆盖已有存档或备份");
        string name=".import-"+Guid.NewGuid().ToString("N");
        string temp=Path.Combine(saves,name), aux=Path.Combine(mod,"saves",name);
        string dest=Path.Combine(mod,"saves",target);
        string published=null;
        try {
            Directory.CreateDirectory(temp);
            for(int i=0;i<3;i++)File.WriteAllBytes(Path.Combine(temp,Files[i]),Data[i]);
            if(Data[3].Length>0) {
                string digest=Hex(Data[0]);
                string body="YSXMOD1 "+target+" "+digest+"\n"+VerifiedBody(Data[3],Slot,digest);
                byte[] record=Utf.GetBytes(body+Hash(body)+"\n");
                VerifiedBody(record,target,digest);
                Directory.CreateDirectory(aux);
                File.WriteAllBytes(Path.Combine(aux,digest+".modsave"),record);
                Directory.Move(aux,dest);
                published=Path.Combine(dest,digest+".modsave");
            }
            Directory.Move(temp,Path.Combine(saves,target));
        } catch {
            if(published!=null) {
                File.Delete(published);
                if(!Directory.EnumerateFileSystemEntries(dest).Any())Directory.Delete(dest);
            }
            throw;
        } finally {
            if(Directory.Exists(temp))Directory.Delete(temp,true);
            if(Directory.Exists(aux))Directory.Delete(aux,true);
        }
    }
}

class ShareWindow:Form {
    [DllImport("shell32.dll")] static extern int SHGetKnownFolderPath(ref Guid key,uint flags,IntPtr token,out IntPtr path);
    readonly string mod=Directory.GetParent(AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\')).FullName;
    readonly string saves;
    readonly ListBox list=new ListBox();
    readonly ComboBox slots=new ComboBox();
    readonly TextBox preview=new TextBox();
    readonly Button import=new Button();
    SavePackage pending;
    internal static string GameFolder() {
        Guid known=new Guid("4C5C32FF-BB9D-43B0-B5B4-2D72E54EAAA4");
        IntPtr ptr;
        Marshal.ThrowExceptionForHR(SHGetKnownFolderPath(ref known,0,IntPtr.Zero,out ptr));
        try {return Path.Combine(Marshal.PtrToStringUni(ptr),"Falcom","YsX_PN");}
        finally {Marshal.FreeCoTaskMem(ptr);}
    }
    void Run(Action act) {
        try {act();} catch(Exception ex){MessageBox.Show(this,ex.Message,"存档分享",MessageBoxButtons.OK,MessageBoxIcon.Warning);}
    }
    void Reload() {
        pending=null;
        import.Enabled=false;
        list.Items.Clear();
        slots.Items.Clear();
        preview.Clear();
        foreach(var path in Directory.GetDirectories(saves,"save???").OrderBy(x=>x)){
            try {list.Items.Add(SavePackage.Label(path));}
            catch(Exception){list.Items.Add(Path.GetFileName(path)+"    无法读取存档信息");}
        }
        for(int i=1;i<=224;i++){
            string slot="save"+i.ToString("000");
            if(SavePackage.Free(saves,mod,slot))slots.Items.Add(slot);
        }
        if(slots.Items.Count>0)slots.SelectedIndex=0;
        if(list.Items.Count>0)list.SelectedIndex=0;
    }
    void SelectLocal() {
        pending=null;
        import.Enabled=false;
        preview.Clear();
        if(list.SelectedItem==null)return;
        string dir=Path.Combine(saves,list.SelectedItem.ToString().Substring(0,7));
        var p=SavePackage.Capture(dir,mod);
        preview.Text=p.Summary.Replace("\n",Environment.NewLine)+Environment.NewLine+Environment.NewLine+p.Report;
    }
    void ExportLocal() {
        if(list.SelectedItem==null)return;
        var p=SavePackage.Capture(Path.Combine(saves,list.SelectedItem.ToString().Substring(0,7)),mod);
        using(var d=new SaveFileDialog{Filter="伊苏 X 存档分享包|*.ysxsave",FileName="YsX_"+p.Slot+"_"+DateTime.Now.ToString("yyyyMMdd_HHmmss")+".ysxsave"}){
            if(d.ShowDialog(this)!=DialogResult.OK)return;
            p.Export(d.FileName);
            MessageBox.Show(this,"已导出并附带可用的模组记录。\n"+d.FileName);
        }
    }
    void Choose() {
        using(var d=new OpenFileDialog{Filter="伊苏 X 存档分享包|*.ysxsave"}){
            if(d.ShowDialog(this)!=DialogResult.OK)return;
            list.ClearSelected();
            pending=null;
            import.Enabled=false;
            pending=SavePackage.Open(d.FileName,mod);
            preview.Text="待导入    "+pending.Summary.Replace("\n",Environment.NewLine)+Environment.NewLine+
                Environment.NewLine+pending.Report+Environment.NewLine+"读档时按实际启用的模组转换道具编号。";
            import.Enabled=slots.SelectedIndex>=0;
            if(!import.Enabled)MessageBox.Show(this,"没有可用的空槽。");
        }
    }
    void Install() {
        if(pending==null || slots.SelectedItem==null)return;
        string target=slots.SelectedItem.ToString();
        if(MessageBox.Show(this,"仅接收来自可信玩家的存档。请先离开游戏的读写界面。\n\n"+pending.Summary+
            "\n\n导入到空槽 "+target+" ？","确认导入",MessageBoxButtons.YesNo,MessageBoxIcon.Question,
            MessageBoxDefaultButton.Button2)!=DialogResult.Yes)return;
        pending.Install(saves,mod,target);
        MessageBox.Show(this,"已导入 "+target+"。请重新打开读取界面，若未刷新请重启游戏。");
        Reload();
    }
    public ShareWindow(){
        saves=GameFolder();
        Text="伊苏 X    |    存档分享";
        StartPosition=FormStartPosition.CenterScreen;
        Font=new Font("Microsoft YaHei UI",10);
        AutoScaleMode=AutoScaleMode.Dpi;
        ClientSize=new Size(840,500);
        FormBorderStyle=FormBorderStyle.FixedSingle;
        MaximizeBox=false;
        Controls.Add(new Label{Text="本机存档",Left=20,Top=17,Width=400});
        Controls.Add(new Label{Text="存档信息与模组检查",Left=450,Top=17,Width=360});
        list.SetBounds(20,50,410,343);
        list.HorizontalScrollbar=true;
        preview.Multiline=true;
        preview.ReadOnly=true;
        preview.BackColor=Color.White;
        preview.ScrollBars=ScrollBars.Vertical;
        preview.SetBounds(450,50,370,340);
        var export=new Button{Text="导出选中存档",Left=20,Top=399,Width=160,Height=36};
        var refresh=new Button{Text="刷新",Left=190,Top=399,Width=90,Height=36};
        var open=new Button{Text="打开分享包",Left=450,Top=399,Width=120,Height=36};
        slots.DropDownStyle=ComboBoxStyle.DropDownList;
        slots.SetBounds(580,403,115,30);
        import.SetBounds(705,399,115,36);
        import.Text="导入空槽";
        Controls.AddRange(new Control[]{list,preview,export,refresh,open,slots,import});
        Controls.Add(new Label{Text="只导入到空槽，保留原存档和本机编号。分享包不包含模组本体。",Left=20,Top=455,Width=800});
        refresh.Click+=(s,e)=>Run(Reload);
        list.SelectedIndexChanged+=(s,e)=>Run(SelectLocal);
        export.Click+=(s,e)=>Run(ExportLocal);
        open.Click+=(s,e)=>Run(Choose);
        import.Click+=(s,e)=>Run(Install);
        Shown+=(s,e)=>Run(Reload);
    }
    [STAThread] static void Main(){
        Application.EnableVisualStyles();
        try {Application.Run(new ShareWindow());}
        catch(Exception ex){MessageBox.Show(ex.Message,"存档分享");}
    }
}
