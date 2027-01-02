// Portable.cs : la version portable. Un seul programme : il construit le jeu depuis le disque du joueur, puis le lance. Rien n'est écrit hors de son dossier.
//   --prepare [--game=DISQUE] [--bios=FICHIER] [--data DOSSIER]   construit sans fenêtre, en disant où il en est (pour un lanceur)
//   --play [--windowed] [--4x3] [--data DOSSIER]                  lance le jeu construit ; pas encore construit : la fenêtre
//   --setup                                                       la fenêtre, même si le jeu est construit
using System; using System.Diagnostics; using System.IO; using System.Linq; using System.Reflection; using System.Runtime.InteropServices; using System.Text; using System.Threading; using System.Windows.Forms;
[assembly: AssemblyTitle("Steep Slope Sliders HD Recomp")] [assembly: AssemblyProduct("Steep Slope Sliders HD Recomp")] [assembly: AssemblyCompany("Kitsuge Team")] [assembly: AssemblyVersion("1.0.8.0")] [assembly: AssemblyFileVersion("1.0.8.0")]
namespace Kitsuge
{
    static class Portable
    {
        static StreamWriter sortie;
        static void Dit(string s) { try { sortie.WriteLine(s); } catch (IOException) { } }
        static string Option(string[] a, string nom) { for (int i = 0; i < a.Length; i++) { if (a[i].StartsWith(nom + "=", StringComparison.Ordinal)) return a[i].Substring(nom.Length + 1); if (a[i] == nom && i + 1 < a.Length) return a[i + 1]; } return null; }
        [STAThread] static int Main(string[] a)
        {
            sortie = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true }; Moteur.Portable = true;
            string donnees = Option(a, "--data"); if (string.IsNullOrEmpty(donnees)) donnees = Environment.GetEnvironmentVariable("RECOMPLAUNCHER_DATA"); if (string.IsNullOrEmpty(donnees)) donnees = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "recompdata");
            string ou = Path.Combine(Path.GetFullPath(donnees), "game");
            if (a.Contains("--prepare")) return Seul(() => Preparer(ou, Option(a, "--game"), Option(a, "--bios")), () => { Dit("The game is already being set up in another window."); return 1; });
            if (Moteur.Source(ou) == null || a.Contains("--setup"))
            {
                bool jouer = false; Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false);
                Seul(() => { using (var f = new Fenetre(0, ou)) { Application.Run(f); jouer = f.Lancer; } return 0; }, () => 0); if (!jouer) return 0;
            }
            return Jouer(ou, a);
        }
        static int Seul(Func<int> f, Func<int> sinon) { bool seul; using (new Mutex(true, "kitsuge-saturn-recomp", out seul)) return seul ? f() : sinon(); }

        static int Jouer(string ou, string[] a)
        {
            string args = Moteur.Arguments(ou); if (a.Contains("--windowed")) args = args.Replace(" --fullscreen", ""); if (a.Contains("--4x3")) args = args.Replace(" --widescreen", "");
            try { using (var p = Process.Start(new ProcessStartInfo(Path.Combine(ou, Jeu.Exe), args) { WorkingDirectory = ou, UseShellExecute = false })) { AllowSetForegroundWindow(p.Id); p.WaitForExit(); return p.ExitCode; } }
            catch (System.ComponentModel.Win32Exception x) { Dit("Windows or an antivirus blocked the game. " + x.Message); return 20; }
        }
        [DllImport("user32.dll")] static extern bool AllowSetForegroundWindow(int p);

        static int Preparer(string ou, string jeu, string bios)
        {
            string tmp = Path.Combine(Path.GetTempPath(), "kitsuge_" + Process.GetCurrentProcess().Id), entree = "game"; var stop = CancellationToken.None; if (jeu == "") jeu = null; if (bios == "") bios = null;
            try
            {
                Dit("progress 0.01 Checking your copy"); Directory.CreateDirectory(tmp); string outil = Path.Combine(tmp, "fabrique.exe"); using (var s = Outils.Res("fabrique.exe")) using (var o = File.Create(outil)) s.CopyTo(o);
                string source = Moteur.Source(ou); bool pret = source != null && (jeu == null || source == Moteur.Signature(jeu) || source == Feuille(jeu));
                if (bios != null && !(pret && Moteur.ABruitages(ou))) { entree = "bios"; Moteur.Bruitages(bios, outil, Path.Combine(tmp, "sons"), stop); entree = "game"; }
                if (!pret)
                {
                    // une nouvelle version : la copie du disque déjà là suffit, si c'est bien la même
                    bool gardee = Moteur.Installe(ou) && File.Exists(Path.Combine(ou, "disc", Moteur.Image(ou))); string avant = Moteur.Origine(ou); Disque d = null;
                    if (jeu != null && !(gardee && avant != "" && (avant == Moteur.Signature(jeu) || avant == Feuille(jeu)))) d = Moteur.Lire(jeu, outil, stop);
                    else if (!gardee) { entree = null; throw new Souci("Your copy of the game is needed: choose your Japanese disc (" + Jeu.Produit + "), then set up again."); }
                    entree = null; if (d != null && Outils.PlaceLibre(ou) < Moteur.Besoin(d)) throw new Souci("There is not enough room on this drive: " + (Moteur.Besoin(d) >> 20) + " MB are needed.");
                    string vu = ""; var porte = new object(); double haut = 0;
                    new Moteur { Avance = (e, p) => { lock (porte) { haut = Math.Max(haut, Moteur.Poids.Take(e).Sum() + Moteur.Poids[e] * p); var t = (.02 + .97 * haut).ToString("0.00", System.Globalization.CultureInfo.InvariantCulture) + " " + Moteur.Etapes[e]; if (t != vu) Dit("progress " + (vu = t)); } } }.Construire(d, ou, false, stop);
                }
                if (Directory.Exists(Path.Combine(tmp, "sons"))) Moteur.PoserBruitages(Path.Combine(tmp, "sons"), ou);
                Dit(pret ? "progress 1 Already built" : "progress 1 Ready to play"); return 0;
            }
            catch (Exception x)
            {
                string m = (x is Souci ? x.Message : x is UnauthorizedAccessException ? "Windows refuses to write in this folder. " + x.Message : x is IOException ? "A file could not be read or written. " + x.Message : x is System.ComponentModel.Win32Exception ? "Windows or an antivirus blocked one of the tools. " + x.Message : "Unexpected problem: " + x.GetType().Name + " " + x.Message).Replace("\r", "").Replace("\n", " ");
                if (entree != null && x is Souci) Dit("wrong-input " + entree + " " + m); Dit(m); return 1;
            }
            finally { try { Directory.Delete(tmp, true); } catch (Exception) { } }
        }
        /// <summary>La signature de la feuille .cue, si c'est une de ses pistes qui est donnée.</summary>
        static string Feuille(string f) { try { return f.EndsWith(".cue", StringComparison.OrdinalIgnoreCase) || f.EndsWith(".chd", StringComparison.OrdinalIgnoreCase) ? null : Moteur.Signature(Moteur.FeuilleDe(f)); } catch (Exception) { return null; } }
    }
}
