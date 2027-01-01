// Moteur.cs : du disque du joueur au jeu construit. Le disque n'est jamais modifié ; rien n'est remplacé avant que tout soit prêt.
using System; using System.Collections.Generic; using System.IO; using System.Linq; using System.Text; using System.Text.RegularExpressions; using System.Threading; using System.Threading.Tasks;
namespace Kitsuge
{
    class Disque { public string Fichier, Nom; public int Verdict = 99; public List<string> Pistes = new List<string>(); public string Manque; public long Taille { get { return Pistes.Sum(f => new FileInfo(f).Length); } } }
    class Moteur
    {
        public Action<int, double> Avance = (e, p) => { }; // étape, part faite
        public static readonly string[] Etapes = { "Copying your disc", "Reading the game's code", "Rebuilding the HD backdrops", "Compiling the game for this PC", "Putting it all together" };
        public static readonly double[] Poids = { .06, .03, .06, .82, .03 };
        const string Chantier = "_build", Garde = "compiled", Temoin = "ready.txt";
        /// <summary>La version portable (Portable.cs) : les sauvegardes sont à côté du dossier du jeu, et rien n'est écrit ailleurs. Sans installed.txt, le jeu ne cherche pas de mise à jour : c'est au lanceur de le faire.</summary>
        public static bool Portable; static string Liste { get { return Portable ? "files.txt" : "installed.txt"; } }
        public static string Saves(string ou) { return Path.Combine(Portable ? Path.GetDirectoryName(ou) : ou, "saves"); }
        /// <summary>Le disque dont vient le jeu construit, ou null si la construction n'est pas allée au bout.</summary>
        public static string Source(string ou) { try { var l = File.ReadAllLines(Path.Combine(ou, Temoin)); return Installe(ou) && l[0] == Jeu.Version + " " + Jeu.Empreinte ? l[1] : null; } catch (Exception) { return null; } }
        public static string Signature(string f) { try { var x = new FileInfo(f); return x.FullName + "|" + x.Length + "|" + x.LastWriteTimeUtc.Ticks; } catch (Exception) { return ""; } }
        // (-O1 : le jeu va aussi vite qu'en -O3 et se compile deux fois plus vite ; les --param : moitié moins de mémoire)
        const string Options = "-quiet -nostdinc -I . -std=gnu++20 -w -mtune=generic -march=nocona -DNDEBUG -O1 -fno-tree-dominator-opts --param ggc-min-expand=10 --param ggc-min-heapsize=32768";

        // ---------- le disque
        static string[] Cue(string f) { var b = File.ReadAllBytes(f); string t; try { t = new UTF8Encoding(false, true).GetString(b); } catch (ArgumentException) { t = Encoding.Default.GetString(b); } return t.TrimStart('\uFEFF').Split('\n').Select(l => l.TrimEnd('\r')).ToArray(); }
        static readonly Regex Ligne = new Regex("^\\s*FILE\\s+(?:\"([^\"]+)\"|(\\S+))\\s+(\\S+)\\s*$", RegexOptions.IgnoreCase);
        static Disque Ouvrir(string f)
        {
            var d = new Disque { Fichier = f, Nom = Path.GetFileName(f) };
            if (f.EndsWith(".chd", StringComparison.OrdinalIgnoreCase)) { d.Pistes.Add(f); return d; }
            foreach (var l in Cue(f)) { var m = Ligne.Match(l); if (!m.Success) continue; var n = m.Groups[1].Success ? m.Groups[1].Value : m.Groups[2].Value; string p; try { p = Path.Combine(Path.GetDirectoryName(f), Path.GetFileName(n.Replace('/', '\\'))); } catch (ArgumentException) { p = n; } if (File.Exists(p)) d.Pistes.Add(p); else d.Manque = d.Manque ?? n; }
            return d;
        }
        /// <summary>Lit le disque donné par son fichier ; une piste .bin mène à la feuille .cue à côté.</summary>
        public static Disque Lire(string f, string outil, CancellationToken stop)
        {
            if (!File.Exists(f)) throw new Souci("This file is not there any more:\n" + f);
            var x = Path.GetExtension(f).ToLowerInvariant(); Disque d = null;
            if (x == ".cue" || x == ".chd") d = Ouvrir(f);
            else { var c = FeuilleDe(f); if (c != null) d = Ouvrir(c); }
            if (d == null) throw new Souci("Choose the .cue file, with its .bin files beside it, or a .chd file.");
            d.Verdict = d.Manque != null ? 98 : Outils.Lancer(outil, "disque \"" + d.Fichier + "\"", Path.GetDirectoryName(outil), stop, null); if (d.Verdict != 0) Refuser(d); return d;
        }
        public static string FeuilleDe(string f) { return Directory.GetFiles(Path.GetDirectoryName(Path.GetFullPath(f)), "*.cue").FirstOrDefault(c => Ouvrir(c).Pistes.Any(p => string.Equals(Path.GetFileName(p), Path.GetFileName(f), StringComparison.OrdinalIgnoreCase))); }
        static void Refuser(Disque d)
        {
            switch (d.Verdict)
            {
                case 12: throw new Souci("This is another version of the game.\nThe Japanese disc is needed (" + Jeu.Produit + ").");
                case 13: throw new Souci("This disc image has no music tracks.\nA complete copy is needed: .cue + .bin with every track, or .chd.");
                case 14: throw new Souci("This is the right game, but its files are not those of the original Japanese disc.\nThe copy may be damaged or patched.");
                case 98: throw new Souci("The .cue file names a file that is not there:\n" + d.Manque);
                default: throw new Souci("This is not a " + Jeu.Nom + " disc.\nThe Japanese Saturn disc is needed (" + Jeu.Produit + ").");
            }
        }
        /// <summary>Cherche le bon disque dans un dossier et ses sous-dossiers.</summary>
        public static Disque Chercher(string dossier, string outil, CancellationToken stop, Action<string> dit)
        {
            var L = new List<string>(); var file = new Queue<KeyValuePair<string, int>>(); file.Enqueue(new KeyValuePair<string, int>(dossier, 0)); bool sansCue = false;
            while (file.Count > 0 && L.Count < 3000)
            {
                stop.ThrowIfCancellationRequested(); var d = file.Dequeue();
                try
                {
                    foreach (var f in Directory.EnumerateFiles(d.Key)) { var x = Path.GetExtension(f).ToLowerInvariant(); if (x == ".cue" || x == ".chd") L.Add(f); else if ((x == ".iso" || x == ".bin" || x == ".img" || x == ".zip" || x == ".7z" || x == ".rar") && Path.GetFileName(f).ToLowerInvariant().Contains(Jeu.Cherche)) sansCue = true; }
                    if (d.Value < 3) foreach (var s in Directory.EnumerateDirectories(d.Key)) file.Enqueue(new KeyValuePair<string, int>(s, d.Value + 1));
                }
                catch (UnauthorizedAccessException) { } catch (IOException) { }
            }
            Func<string, bool> parle = f => f.Substring(dossier.Length).ToLowerInvariant().Contains(Jeu.Cherche);
            Disque mieux = null; int[] rang = { 0, 14, 12, 13, 98, 11, 10 };
            foreach (var f in L.OrderBy(f => parle(f) ? 0 : 1).ThenBy(f => f, StringComparer.OrdinalIgnoreCase))
            {
                dit(Path.GetFileName(f)); Disque d; try { d = Ouvrir(f); } catch (IOException) { continue; } catch (UnauthorizedAccessException) { continue; }
                d.Verdict = d.Manque != null ? 98 : Outils.Lancer(outil, "disque \"" + f + "\"", Path.GetDirectoryName(outil), stop, null);
                if (d.Verdict == 98 && !parle(f)) d.Verdict = 10;
                if (d.Verdict == 0) return d;
                if (mieux == null || Array.IndexOf(rang, d.Verdict) >= 0 && Array.IndexOf(rang, d.Verdict) < Array.IndexOf(rang, mieux.Verdict)) mieux = d;
            }
            if (mieux == null || mieux.Verdict == 10 || mieux.Verdict == 11) throw new Souci(sansCue ? "A disc image seems to be here, but it needs a .cue file next to it, or a .chd file.\nUnpack .zip, .7z or .rar archives first." : "No " + Jeu.Nom + " disc was found in this folder.\nThe installer reads .cue + .bin and .chd images.");
            Refuser(mieux); return null;
        }

        // ---------- les bruitages, tirés du BIOS du joueur (facultatif) ; rangés avec les sauvegardes, que rien ne touche
        public static void Bruitages(string bios, string outil, string vers, CancellationToken stop)
        {
            if (Outils.Lancer(outil, "sons \"" + bios + "\" \"" + vers + "\"", Path.GetDirectoryName(outil), stop, null) != 0) throw new Souci("This is not a Saturn BIOS image that can be read.\nIt should be a 512 KB file. The game also works without it.");
        }
        public static bool ABruitages(string ou) { return File.Exists(Path.Combine(ou, "saves", "menu_sounds", "valider.wav")); }
        public static void PoserBruitages(string de, string ou)
        {
            var v = Path.Combine(ou, "saves", "menu_sounds"); Directory.CreateDirectory(v); foreach (var f in Directory.GetFiles(de, "*.wav")) File.Copy(f, Path.Combine(v, Path.GetFileName(f)), true);
        }

        // ---------- la construction
        static void Copier(string de, string vers, CancellationToken stop, Action<long> fait)
        {
            using (var a = File.OpenRead(de)) using (var b = File.Create(vers)) { var t = new byte[1 << 20]; for (int n; (n = a.Read(t, 0, t.Length)) > 0;) { stop.ThrowIfCancellationRequested(); b.Write(t, 0, n); fait(n); } }
        }
        static void Vider(string d) { for (int i = 0; Directory.Exists(d); i++) try { Directory.Delete(d, true); return; } catch (IOException) { if (i > 20) throw; Thread.Sleep(150); } catch (UnauthorizedAccessException) { if (i > 20) throw; Thread.Sleep(150); } }
        public static bool Installe(string d) { return d != null && File.Exists(Path.Combine(d, Jeu.Exe)) && File.Exists(Path.Combine(d, Liste)); }
        /// <summary>La version posée dans un dossier, ou null.</summary>
        public static string Posee(string d) { try { return Installe(d) ? File.ReadLines(Path.Combine(d, Liste)).First().Split(' ')[1] : null; } catch (Exception) { return null; } }
        /// <summary>Plus ancienne que celle-ci, avec sa copie du disque : elle se met à jour sans rien demander.</summary>
        public static bool Perimee(string d) { Version v; return Version.TryParse(Posee(d) ?? "", out v) && v < new Version(Jeu.Version) && File.Exists(Path.Combine(d, "disc", Image(d))); }
        public static string Image(string d) { return File.Exists(Path.Combine(d, "disc", "game.chd")) ? "game.chd" : "game.cue"; }
        public static string Arguments(string d) { var a = string.Format(Jeu.Lancement, Image(d)); return Portable ? a.Replace("\"saves\\", "\"" + Saves(d) + "\\") : a; }
        public static string Origine(string ou) { try { return File.ReadAllLines(Path.Combine(ou, Temoin))[1]; } catch (Exception) { return ""; } }
        public static long Besoin(Disque d) { return d.Taille + (700L << 20); }

        /// <summary>Construit le jeu dans <paramref name="ou"/>. Tout se fait d'abord dans un dossier à part, puis prend sa place. Sans disque : une mise à jour, avec la copie déjà là.</summary>
        public void Construire(Disque d, string ou, bool bureau, CancellationToken stop)
        {
            Directory.CreateDirectory(ou); string c = Path.Combine(ou, Chantier), n = Path.Combine(c, "new"); Vider(c); Directory.CreateDirectory(n); int repris = 0; string s0 = "";
            try
            {
                // 1. une copie du disque, avec des noms simples
                if (d != null) Directory.CreateDirectory(Path.Combine(n, "disc")); long tout = d == null ? 1 : d.Taille, fait = 0; Action<long> copie = k => { fait += k; Avance(0, (double)fait / tout); };
                if (d == null) { if (!File.Exists(Path.Combine(ou, "disc", Image(ou)))) throw new Souci("The copy of your disc is no longer in the game's folder.\nChoose Install again."); if (Outils.PlaceLibre(ou) < 700L << 20) throw new Souci("There is not enough room on this drive: 700 MB are needed."); }
                else if (d.Fichier.EndsWith(".chd", StringComparison.OrdinalIgnoreCase)) Copier(d.Fichier, Path.Combine(n, "disc", "game.chd"), stop, copie);
                else
                {
                    var noms = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase); var t = new StringBuilder();
                    foreach (var l in Cue(d.Fichier)) { var m = Ligne.Match(l); if (!m.Success) { t.Append(l).Append("\r\n"); continue; } var v = Path.GetFileName((m.Groups[1].Success ? m.Groups[1].Value : m.Groups[2].Value).Replace('/', '\\')); if (!noms.ContainsKey(v)) { noms[v] = "track" + (noms.Count + 1).ToString("00") + ".bin"; Copier(Path.Combine(Path.GetDirectoryName(d.Fichier), v), Path.Combine(n, "disc", noms[v]), stop, copie); } t.Append("FILE \"" + noms[v] + "\" " + m.Groups[3].Value + "\r\n"); }
                    File.WriteAllText(Path.Combine(n, "disc", "game.cue"), t.ToString(), Encoding.ASCII);
                }
                string image = d == null ? "\"..\\disc\\" + Image(ou) + "\"" : "\"new\\disc\\" + Image(n) + "\"", journal = "";
                // 2. les outils, puis le code du jeu lu sur le disque et traduit en C++
                Avance(1, 0); using (var s = Outils.Res("pieces.lzma")) using (var z = new MemoryStream(Lzma.Dec(Outils.Lire(s, (int)s.Length)))) Outils.Deballer(z, c, stop);
                Avance(1, .5); string f = Path.Combine(c, "fabrique.exe"), cc = Path.Combine(c, "cc"); var err = new StringBuilder();
                if (Outils.Lancer(f, "code " + image + " adresses.txt blocks.txt", c, stop, null) != 0) throw new Souci("The game's code could not be read from the disc.");
                if (Outils.Lancer(Path.Combine(c, "py", "python3.exe"), "-E -S -X utf8 py/recomp.py --blocks blocks.txt --ops py/sh2_ops.h --out cc/gen --per-file 200 --stops \"" + Jeu.Arrets + "\" --region 00200000-00300000 --region 06002000-08000000", c, stop, null, err) != 0) Echec("translate", err);
                // 3. les fonds
                Avance(2, 0); using (var s = Outils.Res("fonds.bin")) if (s != null)
                { Outils.Deballer(s, c, stop); if (Outils.Lancer(f, "fonds " + image + " dif new\\fonds", c, stop, l => { var m = Regex.Match(l, "^(\\d+)/(\\d+)$"); if (m.Success) Avance(2, double.Parse(m.Groups[1].Value) / double.Parse(m.Groups[2].Value)); }) != 0) throw new Souci("The HD backdrops could not be rebuilt."); Vider(Path.Combine(c, "dif")); }
                // 4. la compilation, les plus gros fichiers d'abord
                Avance(3, 0); Directory.CreateDirectory(Path.Combine(cc, "s")); var G = new DirectoryInfo(Path.Combine(cc, "gen")).GetFiles("*.cpp").OrderByDescending(x => x.Length).ToArray(); long poids = G.Sum(x => x.Length), pret = 0; int suivant = -1, encours = 0; long pris = 0; Exception mal = null; var porte = new object();
                // (un morceau déjà compilé par la version d'avant, avec le même outil et le même code, est repris)
                string commun = Outils.Sha(Encoding.UTF8.GetBytes(Options + Outils.Sha(Path.Combine(cc, "cc1plus.exe")) + Outils.Sha(Path.Combine(cc, "as.exe")) + string.Concat(Directory.GetFiles(cc, "*.h").Concat(Directory.GetFiles(Path.Combine(cc, "gen"), "*.h")).OrderBy(x => x, StringComparer.Ordinal).Select(Outils.Sha)))); Directory.CreateDirectory(Path.Combine(n, Garde));
                long budget = Outils.Libre() - 900;
                using (var fin = CancellationTokenSource.CreateLinkedTokenSource(stop))
                {
                    var T = Enumerable.Range(0, Math.Min(G.Length, Math.Min(16, Environment.ProcessorCount))).Select(_ => Task.Factory.StartNew(() =>
                    {
                        try
                        {
                            for (int i; (i = Interlocked.Increment(ref suivant)) < G.Length;)
                            {
                                string b = Path.GetFileNameWithoutExtension(G[i].Name); var e = new StringBuilder();
                                string o = Path.Combine(cc, "s", b + ".o"), garde = Path.Combine(Garde, b + "_" + Outils.Sha(Encoding.UTF8.GetBytes(commun + Outils.Sha(G[i].FullName))).Substring(0, 20) + ".o");
                                if (File.Exists(Path.Combine(ou, garde))) { File.Copy(Path.Combine(ou, garde), o); Interlocked.Increment(ref repris); }
                                else
                                {
                                    long besoin = 120 + G[i].Length / 5000; // (Mo, mesurés)
                                    lock (porte) { while (encours > 0 && (pris + besoin > budget || Outils.Libre() < besoin + 500)) { Monitor.Wait(porte, 300); fin.Token.ThrowIfCancellationRequested(); } encours++; pris += besoin; }
                                    try { if (Outils.Lancer(Path.Combine(cc, "cc1plus.exe"), Options + " gen/" + b + ".cpp -o s/" + b + ".s", cc, fin.Token, null, e) != 0) Echec("compile " + b, e); }
                                    finally { lock (porte) { encours--; pris -= besoin; Monitor.PulseAll(porte); } }
                                    if (Outils.Lancer(Path.Combine(cc, "as.exe"), "s/" + b + ".s -o s/" + b + ".o", cc, fin.Token, null, e) != 0) Echec("assemble " + b, e);
                                    File.Delete(Path.Combine(cc, "s", b + ".s"));
                                }
                                File.Copy(o, Path.Combine(n, garde), true); Avance(3, (double)Interlocked.Add(ref pret, G[i].Length) / poids);
                            }
                        }
                        catch (Exception x) { if (!(x is OperationCanceledException)) Interlocked.CompareExchange(ref mal, x, null); fin.Cancel(); }
                    }, TaskCreationOptions.LongRunning)).ToArray();
                    Task.WaitAll(T);
                }
                stop.ThrowIfCancellationRequested(); if (mal != null) throw mal;
                // 5. le programme
                Avance(4, 0); Func<string, string> tous = x => string.Join(" ", Directory.GetFiles(Path.Combine(cc, x), "*.o").Select(p => x + "/" + Path.GetFileName(p)).OrderBy(p => p, StringComparer.Ordinal));
                File.WriteAllText(Path.Combine(cc, "liens.txt"), File.ReadAllText(Path.Combine(cc, "liens.modele")).Replace("@OBJETS@", tous("obj") + " " + tous("s")), new UTF8Encoding(false));
                Action refaire = () => { Vider(Path.Combine(ou, Garde)); Vider(c); Construire(d, ou, bureau, stop); }; // (un morceau gardé était abîmé : tout refaire)
                if (Outils.Lancer(Path.Combine(cc, "ld.exe"), "@liens.txt", cc, stop, null, err) != 0) { if (repris > 0) { refaire(); return; } Echec("link", err); }
                string exe = Path.Combine(cc, "jeu.exe"), sha = Outils.Sha(exe); journal = sha;
                if (Jeu.Empreinte.Length > 1 && sha != Jeu.Empreinte && repris > 0) { refaire(); return; }
                if (Jeu.Empreinte.Length > 1 && sha != Jeu.Empreinte) throw new Souci("The program built here is not the expected one.\nNothing was installed. Please report this on the project page.");
                foreach (var x in Directory.GetFiles(Path.Combine(c, "jeu"), "*", SearchOption.AllDirectories)) { var v = Path.Combine(n, x.Substring(c.Length + 5)); Directory.CreateDirectory(Path.GetDirectoryName(v)); File.Move(x, v); }
                File.Move(exe, Path.Combine(n, Jeu.Exe)); stop.ThrowIfCancellationRequested();
                // 6. mise en place : à partir d'ici, plus d'annulation
                Avance(4, .7); var L = Directory.GetFiles(n, "*", SearchOption.AllDirectories).Select(x => x.Substring(n.Length + 1)).OrderBy(x => x).ToList();
                var vieux = File.Exists(Path.Combine(ou, Liste)) ? File.ReadAllLines(Path.Combine(ou, Liste)).Skip(1).ToList() : new List<string>(); if (d == null) L.AddRange(vieux.Where(x => x.StartsWith("disc\\", StringComparison.OrdinalIgnoreCase)));
                if (File.Exists(Path.Combine(ou, Jeu.Exe))) try { File.Delete(Path.Combine(ou, Jeu.Exe)); } catch (Exception) { throw new Souci("The game is running. Close it, then try again."); }
                if (Portable) { s0 = d == null ? Origine(ou) : Signature(d.Fichier); File.Delete(Path.Combine(ou, Temoin)); }
                foreach (var x in L.Where(x => File.Exists(Path.Combine(n, x)))) { var v = Path.Combine(ou, x); Directory.CreateDirectory(Path.GetDirectoryName(v)); if (File.Exists(v)) File.Delete(v); File.Move(Path.Combine(n, x), v); }
                foreach (var x in vieux.Except(L, StringComparer.OrdinalIgnoreCase)) Effacer(ou, x);
                var r = Path.Combine(Saves(ou), Path.GetFileName(Jeu.Sauvegarde)); Directory.CreateDirectory(Path.GetDirectoryName(r)); if (!File.Exists(r)) File.WriteAllText(r, Jeu.Reglages);
                if (!Portable) L.Add(Jeu.Dossier + ".lnk"); File.WriteAllLines(Path.Combine(ou, Liste), new[] { "version " + Jeu.Version + " " + journal }.Concat(L), new UTF8Encoding(false));
                foreach (var x in new[] { ou, bureau ? Bureau : null }) if (x != null && !Portable) Outils.Raccourci(Path.Combine(x, Jeu.Dossier + ".lnk"), Path.Combine(ou, Jeu.Exe), Arguments(ou), ou, Path.Combine(ou, "icone.ico"));
                if (Portable) File.WriteAllLines(Path.Combine(ou, Temoin), new[] { Jeu.Version + " " + Jeu.Empreinte, s0 }); // (en dernier : sans lui, tout est à refaire)
                Avance(4, 1);
            }
            finally { try { Vider(c); } catch (Exception) { } }
        }
        /// <summary>Attend que le jeu, qui vient de lancer la mise à jour, soit bien fermé.</summary>
        public static void AttendreFermeture(string ou, CancellationToken stop)
        {
            for (int i = 0; i < 100; i++) { stop.ThrowIfCancellationRequested(); try { using (File.Open(Path.Combine(ou, Jeu.Exe), FileMode.Open, FileAccess.ReadWrite, FileShare.None)) return; } catch (IOException) { } catch (UnauthorizedAccessException) { } Thread.Sleep(200); }
            throw new Souci("The game is running. Close it, then try again.");
        }
        static void Echec(string quoi, StringBuilder e) { throw new Souci("This step failed: " + quoi + "\n" + string.Join(" ", e.ToString().Split('\n').Select(l => l.Trim()).Where(l => l != "").Take(2)) + "\nAn antivirus may have blocked it."); }
        public static string Bureau = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
        static void Effacer(string ou, string x) { if (x.Trim() == "" || Path.IsPathRooted(x) || x.Contains("..")) return; try { File.Delete(Path.Combine(ou, x)); } catch (Exception) { } }
        /// <summary>Retire seulement les fichiers que l'installateur a posés. Les sauvegardes restent.</summary>
        public static void Retirer(string ou)
        {
            try { File.Delete(Path.Combine(ou, Jeu.Exe)); } catch (Exception) { throw new Souci("The game is running. Close it, then try again."); }
            var L = File.ReadAllLines(Path.Combine(ou, Liste)).Skip(1).ToList(); foreach (var x in L) Effacer(ou, x);
            foreach (var x in L.Select(Path.GetDirectoryName).Where(x => x != "").Distinct()) try { Directory.Delete(Path.Combine(ou, x)); } catch (Exception) { }
            Effacer(ou, "_update\\Setup.exe"); try { Directory.Delete(Path.Combine(ou, "_update")); } catch (Exception) { }
            Effacer(ou, Liste); try { File.Delete(Path.Combine(Bureau, Jeu.Dossier + ".lnk")); } catch (Exception) { }
            try { Directory.Delete(ou); } catch (Exception) { }
        }
    }
}
