using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Reflection;
using System.Runtime.Remoting.Messaging;
using System.Runtime.Remoting.Proxies;
using System.Text;
using System.Windows.Forms;

// Keep the user's matching SDRSharp.Common/Radio assemblies outside the native receiver.
// .NET Framework transparent proxies allow several historical interface revisions.
internal sealed class Receiver : RealProxy, IDisposable {
    readonly TcpClient tcp = new TcpClient();
    readonly StreamReader input;
    readonly StreamWriter output;
    PropertyChangedEventHandler changed;
    internal Receiver(Type contract, int port) : base(contract) {
        tcp.Connect(IPAddress.Loopback, port);
        tcp.ReceiveTimeout = 1500;
        tcp.SendTimeout = 1500;
        input = new StreamReader(tcp.GetStream(), Encoding.ASCII);
        output = new StreamWriter(tcp.GetStream(), Encoding.ASCII) { NewLine = "\n", AutoFlush = true };
    }
    string Read() {
        var result = input.ReadLine();
        if (result == null || result.StartsWith("RPRT -", StringComparison.Ordinal)) throw new IOException("Receiver command failed: " + result);
        return result;
    }
    string Query(string command) { output.WriteLine(command); return Read(); }
    string[] Mode() { var mode = Query("m"); return new[] { mode == "FM" ? "NFM" : mode, Read() }; }
    void Set(string command, string property) {
        if (Query(command) != "RPRT 0") throw new IOException("Receiver rejected " + property);
        if (changed != null) changed(GetTransparentProxy(), new PropertyChangedEventArgs(property));
    }
    object Dispatch(IMethodCallMessage call) {
        var method = (MethodInfo)call.MethodBase;
        switch (method.Name) {
        case "add_PropertyChanged": changed += (PropertyChangedEventHandler)call.Args[0]; return null;
        case "remove_PropertyChanged": changed -= (PropertyChangedEventHandler)call.Args[0]; return null;
        case "get_Frequency": return long.Parse(Query("f"), CultureInfo.InvariantCulture);
        case "set_Frequency": Set("F " + Convert.ToInt64(call.Args[0]).ToString(CultureInfo.InvariantCulture), "Frequency"); return null;
        case "get_FilterBandwidth": return int.Parse(Mode()[1], CultureInfo.InvariantCulture);
        case "set_FilterBandwidth": Set("M " + Mode()[0] + " " + Convert.ToInt32(call.Args[0]).ToString(CultureInfo.InvariantCulture), "FilterBandwidth"); return null;
        case "get_DetectorType": return Enum.Parse(method.ReturnType, Mode()[0], true);
        case "set_DetectorType": Set("M " + call.Args[0].ToString().ToUpperInvariant() + " 0", "DetectorType"); return null;
        case "get_CenterFrequency": return long.Parse(Query("sdrx_center"), CultureInfo.InvariantCulture);
        case "get_RFBandwidth": return int.Parse(Query("sdrx_rate"), CultureInfo.InvariantCulture);
        case "get_IsPlaying": return Query("sdrx_running") == "1";
        // Frequencies are already exposed in final RF coordinates. The shim has no second converter stage.
        case "get_FrequencyShiftEnabled": return false;
        case "set_FrequencyShiftEnabled": if (!(bool)call.Args[0]) return null; break;
        case "set_FrequencyShift": if (Convert.ToInt64(call.Args[0]) == 0) return null; break;
        case "get_RdsProgramService": return Encoding.UTF8.GetString(Convert.FromBase64String(Query("sdrx_ps").Substring(4)));
        case "get_FrequencyShift": return 0L;
        case "ToString": return "SDRX receiver";
        }
        throw new NotSupportedException("SDRX control-panel bridge: " + method.Name);
    }
    public override IMessage Invoke(IMessage message) {
        var call = (IMethodCallMessage)message;
        try { return new ReturnMessage(Dispatch(call), null, 0, call.LogicalCallContext, call); }
        catch (Exception error) { return new ReturnMessage(error, call); }
    }
    public void Dispose() { tcp.Close(); }
}
internal static class SharpBridge {
    [STAThread] static int Main(string[] args) {
        if (args.Length != 4) return 2;
        try {
            string pluginPath = Path.GetFullPath(args[0]);
            string[] dirs = {Path.GetDirectoryName(pluginPath), Path.GetFullPath(args[1])};
            AppDomain.CurrentDomain.AssemblyResolve += delegate(object sender, ResolveEventArgs eventArgs) {
                string name = new AssemblyName(eventArgs.Name).Name;
                if (Path.GetFileName(name) != name) return null;
                foreach (string dir in dirs) {
                    string path = Path.Combine(dir, name + ".dll");
                    if (File.Exists(path)) return Assembly.LoadFrom(path);
                }
                return null;
            };
            using (Process parent = Process.GetProcessById(int.Parse(args[3], CultureInfo.InvariantCulture))) {
                parent.EnableRaisingEvents = true;
                parent.Exited += delegate { Environment.Exit(0); };
                if (parent.HasExited) return 0;
                Application.SetUnhandledExceptionMode(UnhandledExceptionMode.ThrowException);
                Application.EnableVisualStyles();
                var pluginType = Assembly.LoadFrom(pluginPath).GetExportedTypes().FirstOrDefault(t => !t.IsAbstract && t.GetInterface("SDRSharp.Common.ISharpPlugin") != null);
                if (pluginType == null) throw new InvalidDataException("Missing SDRSharp.Common.ISharpPlugin");
                var contract = pluginType.GetInterface("SDRSharp.Common.ISharpPlugin");
                var init = contract.GetMethod("Initialize");
                var controlType = init.GetParameters()[0].ParameterType;
                using (var receiver = new Receiver(controlType, int.Parse(args[2], CultureInfo.InvariantCulture))) {
                    object plugin = Activator.CreateInstance(pluginType);
                    init.Invoke(plugin, new object[]{receiver.GetTransparentProxy()});
                    try {
                        var gui = contract.GetProperty("GuiControl").GetValue(plugin, null) as Control;
                        if (gui == null) throw new InvalidDataException("Plugin has no WinForms panel");
                        string title = Convert.ToString(contract.GetProperty("DisplayName").GetValue(plugin, null));
                        using (var window = new Form {Text = "SDRX · " + title, Width = Math.Max(430, gui.Width+32), Height = Math.Max(300, gui.Height+54)}) {
                            gui.Dock = DockStyle.Fill; window.Controls.Add(gui);
                            window.Shown += delegate { Console.WriteLine("READY " + title); Console.Out.Flush(); };
                            if (Environment.GetEnvironmentVariable("SDRX_BRIDGE_PROBE") == "1") {
                                window.ShowInTaskbar = false; window.Opacity = 0;
                                window.Shown += delegate { window.BeginInvoke(new Action(window.Close)); };
                            }
                            Application.Run(window);
                        }
                    } finally { contract.GetMethod("Close").Invoke(plugin,null); }
                }
            }
            return 0;
        } catch (Exception error) {
            Console.Error.WriteLine(error.GetBaseException().Message);
            var types = error as ReflectionTypeLoadException;
            return error.GetBaseException() is BadImageFormatException || (types != null && types.LoaderExceptions.Any(e => e is BadImageFormatException)) ? 3 : 1;
        }
    }
}
