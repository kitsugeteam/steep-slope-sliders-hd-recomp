// Outils.cs : pièces embarquées, programmes lancés, raccourcis, place et mémoire
using System; using System.Collections.Generic; using System.Diagnostics; using System.IO; using System.Reflection; using System.Runtime.InteropServices; using System.Security.Cryptography; using System.Text; using System.Threading;
namespace Kitsuge
{
    public class Souci : Exception { public Souci(string m) : base(m) { } }
    static class Outils
    {
        public static Stream Res(string n) { return Assembly.GetExecutingAssembly().GetManifestResourceStream(n); }
        public static byte[] Lire(Stream s, int n) { var b = new byte[n]; for (int i = 0; i < n;) { int k = s.Read(b, i, n - i); if (k <= 0) throw new Souci("This installer is damaged. Download it again."); i += k; } return b; }
        static int Entier(Stream s) { return BitConverter.ToInt32(Lire(s, 4), 0); }
        /// <summary>Un paquet : nombre de fichiers, puis nom, taille et octets de chacun.</summary>
        public static void Deballer(Stream s, string ou, CancellationToken stop)
        {
            for (int n = Entier(s); n > 0; n--)
            {
                stop.ThrowIfCancellationRequested(); string nom = Encoding.UTF8.GetString(Lire(s, Entier(s))); int t = Entier(s);
                var f = Path.Combine(ou, nom); Directory.CreateDirectory(Path.GetDirectoryName(f)); File.WriteAllBytes(f, Lire(s, t));
            }
        }
        public static string Sha(string f) { using (var s = File.OpenRead(f)) using (var h = SHA256.Create()) return BitConverter.ToString(h.ComputeHash(s)).Replace("-", "").ToLowerInvariant(); }

        public static string Sha(byte[] b) { using (var h = SHA256.Create()) return BitConverter.ToString(h.ComputeHash(b)).Replace("-", "").ToLowerInvariant(); }
        static readonly List<Process> vivants = new List<Process>();
        public static void ToutArreter() { lock (vivants) foreach (var p in vivants) try { p.Kill(); } catch (Exception) { } }
        /// <summary>Lance un de nos programmes sans fenêtre ; rend son code de sortie.</summary>
        public static int Lancer(string exe, string args, string ou, CancellationToken stop, Action<string> ligne, StringBuilder erreurs = null)
        {
            stop.ThrowIfCancellationRequested();
            using (var p = new Process { StartInfo = new ProcessStartInfo(exe, args) { WorkingDirectory = ou, UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true, StandardOutputEncoding = Encoding.UTF8 } })
            {
                p.StartInfo.EnvironmentVariables["TMP"] = p.StartInfo.EnvironmentVariables["TEMP"] = ou;
                foreach (var v in new[] { "LANG", "LANGUAGE", "LC_ALL", "PYTHONHOME", "PYTHONPATH", "GCC_EXEC_PREFIX", "CPATH" }) p.StartInfo.EnvironmentVariables.Remove(v);
                p.OutputDataReceived += (o, e) => { if (e.Data != null && ligne != null) ligne(e.Data); };
                p.ErrorDataReceived += (o, e) => { if (e.Data != null && erreurs != null) lock (erreurs) erreurs.AppendLine(e.Data); };
                p.Start(); lock (vivants) vivants.Add(p);
                try { p.PriorityClass = ProcessPriorityClass.BelowNormal; } catch (Exception) { }
                p.BeginOutputReadLine(); p.BeginErrorReadLine();
                try { while (!p.WaitForExit(100)) if (stop.IsCancellationRequested) { try { p.Kill(); } catch (Exception) { } p.WaitForExit(); } p.WaitForExit(); }
                finally { lock (vivants) vivants.Remove(p); }
                stop.ThrowIfCancellationRequested(); return p.ExitCode;
            }
        }
        [StructLayout(LayoutKind.Sequential)] struct Memoire { public uint Taille, Charge; public ulong Total, Libre, a, b, c, d, e; }
        [DllImport("kernel32.dll")] static extern bool GlobalMemoryStatusEx(ref Memoire m);
        /// <summary>Mémoire libre, en Mo.</summary>
        public static long Libre() { var m = new Memoire { Taille = 64 }; GlobalMemoryStatusEx(ref m); return (long)(m.Libre >> 20); }
        public static long PlaceLibre(string d) { try { return new DriveInfo(Path.GetPathRoot(Path.GetFullPath(d))).AvailableFreeSpace; } catch (Exception) { return long.MaxValue; } }

        [ComImport, Guid("00021401-0000-0000-C000-000000000046")] class Lien { }
        [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("000214F9-0000-0000-C000-000000000046")]
        interface ILien
        {
            void GetPath(IntPtr a, int b, IntPtr c, uint d); void GetIDList(out IntPtr a); void SetIDList(IntPtr a); void GetDescription(IntPtr a, int b); void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string s);
            void GetWorkingDirectory(IntPtr a, int b); void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string s); void GetArguments(IntPtr a, int b); void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string s);
            void GetHotkey(out short a); void SetHotkey(short a); void GetShowCmd(out int a); void SetShowCmd(int a); void GetIconLocation(IntPtr a, int b, out int c); void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string s, int i);
            void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string s, uint r); void Resolve(IntPtr a, uint b); void SetPath([MarshalAs(UnmanagedType.LPWStr)] string s);
        }
        public static void Raccourci(string lnk, string exe, string args, string ou, string icone)
        {
            var l = (ILien)new Lien(); l.SetPath(exe); l.SetArguments(args); l.SetWorkingDirectory(ou); l.SetIconLocation(icone, 0); l.SetDescription(Jeu.Nom + " " + Jeu.Suite);
            ((System.Runtime.InteropServices.ComTypes.IPersistFile)l).Save(lnk, true);
        }
    }
}
