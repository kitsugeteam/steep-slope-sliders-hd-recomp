// Fenetre.cs : l'interface, dans l'esprit des écrans de réglages de la Saturn, entièrement redessinée. La jaquette du jeu est à droite.
using System; using System.Collections.Generic; using System.Diagnostics; using System.Drawing; using System.Drawing.Drawing2D; using System.Drawing.Imaging; using System.Drawing.Text; using System.IO; using System.Linq; using System.Media; using System.Net; using System.Runtime.InteropServices; using System.Text; using System.Text.RegularExpressions; using System.Threading; using System.Threading.Tasks; using System.Windows.Forms;
namespace Kitsuge
{
    class Choix { public string Texte, Valeur; public Action Fait; public float X, Y, L, H = 34; public char Al = 'c'; public bool Bouton, Coche, Eteint; }
    class Fenetre : Form
    {
        const float LX = 960, LY = 600, PX = 40, PL = 540; // repère du dessin ; le panneau à gauche, la jaquette à droite
        static readonly Color Bleu = Color.FromArgb(24, 104, 148), Vert = Color.FromArgb(20, 98, 52), Rouge = Color.FromArgb(120, 28, 26), Rose = Color.FromArgb(178, 30, 104), Olive = Color.FromArgb(110, 112, 18), Violet = Color.FromArgb(70, 34, 104), Blanc = Color.FromArgb(244, 244, 248), Terne = Color.FromArgb(150, 152, 168), Curseur = Color.FromArgb(142, 108, 92), Jaune = Color.FromArgb(255, 222, 60);
        readonly float E; Graphics g; Bitmap fond; readonly Bitmap jaquette, equipe; readonly string police;
        public List<Choix> C = new List<Choix>(); public int Pris; Action dessin, retour; Disque disque; public string Ou; bool bureau = true; string nouvelle, bios;
        CancellationTokenSource stop; bool occupe; int etape; double part; string note = ""; readonly System.Windows.Forms.Timer tic = new System.Windows.Forms.Timer { Interval = 60 }; DateTime debut;
        readonly Dictionary<string, SoundPlayer> sons = new Dictionary<string, SoundPlayer>(); public bool Muet; readonly string temporaire = Path.Combine(Path.GetTempPath(), "kitsuge_" + Process.GetCurrentProcess().Id);

        public Fenetre(float echelle = 0, string maj = null)
        {
            Text = Jeu.Nom + " " + Jeu.Suite; Icon = new Icon(Outils.Res("icone.ico")); jaquette = Outils.Res("jaquette.jpg") == null ? null : new Bitmap(Outils.Res("jaquette.jpg")); equipe = new Bitmap(Outils.Res("equipe.png"));
            police = new[] { "Bahnschrift SemiBold Condensed", "Bahnschrift Condensed", "Bahnschrift", "Segoe UI" }.First(n => { using (var f = new Font(n, 12)) return f.Name == n || n == "Segoe UI"; });
            var ec = Screen.PrimaryScreen.WorkingArea; using (var h = Graphics.FromHwnd(IntPtr.Zero)) E = echelle > 0 ? echelle : Math.Min(1.25f * h.DpiX / 96, Math.Min(ec.Height * .88f / LY, ec.Width * .92f / LX));
            AutoScaleMode = AutoScaleMode.None; ClientSize = new Size((int)(LX * E), (int)(LY * E)); FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false; StartPosition = FormStartPosition.CenterScreen; DoubleBuffered = true; KeyPreview = true; BackColor = Color.Black;
            Fond(); tic.Tick += (o, e) => Invalidate(); FormClosing += Quitter; FormClosed += (o, e) => { try { if (Directory.Exists(temporaire)) Directory.Delete(temporaire, true); } catch (Exception) { } };
            if (Moteur.Portable) { Ou = maj; if (Moteur.Installe(Ou)) Pret(true); else Accueil(); if (Moteur.Installe(Ou) && Moteur.Source(Ou) == null) Shown += (o, e) => MettreAJour(true); if (Environment.GetEnvironmentVariable("RECOMPLAUNCHER") != "1") ChercherVersion(); return; }
            if (Moteur.Installe(maj)) { Ou = maj; Pret(true); Shown += (o, e) => MettreAJour(true); return; }
            Ou = Memoire; if (Moteur.Installe(Ou)) Pret(true); else { Ou = Defaut; Accueil(); } if (echelle == 0) { Son("menu_apparait"); ChercherVersion(); }
        }
        static string Defaut { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Games", Jeu.Dossier); } }
        const string Cle = @"Software\Kitsuge Team\" + Jeu.Dossier;
        static string Memoire
        {
            get { if (Moteur.Installe(AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\'))) return AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\'); try { using (var k = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(Cle)) return k == null ? null : k.GetValue("Folder") as string; } catch (Exception) { return null; } }
            set { if (Moteur.Portable) return; try { if (value == null) Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(Cle, false); else using (var k = Microsoft.Win32.Registry.CurrentUser.CreateSubKey(Cle)) k.SetValue("Folder", value); } catch (Exception) { } }
        }

        // ---------- dessin
        void Fond()
        {   // des bandes de lumière lavande sur du noir, qui s'éteignent vers les bords
            int w = ClientSize.Width, h = ClientSize.Height; var p = new int[w * h]; const float pas = 40; var r = new Random(1994); var bandes = Enumerable.Range(0, 40).Select(_ => new[] { .55f + .45f * (float)r.NextDouble(), .34f + .16f * (float)r.NextDouble(), .5f + .08f * ((float)r.NextDouble() - .5f) }).ToArray();
            for (int y = 0; y < h; y++)
            {
                float v = y / E / pas + .3f; int k = (int)v; float a = v - k, d = Math.Abs(a - .5f), trait = (float)Math.Exp(-d * d * 420), halo = (float)Math.Exp(-d * d * 17); var b = bandes[k];
                for (int x = 0; x < w; x++)
                {
                    float u = Math.Abs(x / (float)w - b[2]) / b[1], c = u >= 1 ? 0 : (float)(.5 + .5 * Math.Cos(u * Math.PI)); c *= b[0]; float l = halo * .52f * c + trait * .66f * c * c;
                    p[y * w + x] = unchecked((int)0xFF000000) | (int)Math.Min(255, 5 + 178 * l) << 16 | (int)Math.Min(255, 5 + 180 * l) << 8 | (int)Math.Min(255, 12 + 236 * l);
                }
            }
            fond = new Bitmap(w, h, PixelFormat.Format32bppRgb); var q = fond.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, fond.PixelFormat); Marshal.Copy(p, 0, q.Scan0, p.Length); fond.UnlockBits(q);
        }
        RectangleF R(float x, float y, float l, float h) { return new RectangleF(x * E, y * E, l * E, h * E); }
        GraphicsPath Coins(RectangleF r, float c) { c *= E * 2; var p = new GraphicsPath(); p.AddArc(r.X, r.Y, c, c, 180, 90); p.AddArc(r.Right - c, r.Y, c, c, 270, 90); p.AddArc(r.Right - c, r.Bottom - c, c, c, 0, 90); p.AddArc(r.X, r.Bottom - c, c, c, 90, 90); p.CloseFigure(); return p; }
        void Cadre(float x, float y, float l, float h, float c = 5)
        {
            using (var a = Coins(R(x, y, l, h), c)) using (var b = Coins(R(x + 1.6f, y + 1.6f, l - 3.2f, h - 3.2f), c - 1)) using (var s = new Pen(Color.FromArgb(58, 54, 128), 3.4f * E)) using (var t = new LinearGradientBrush(R(x, y - 1, l, h + 2), Color.FromArgb(190, 196, 250), Color.FromArgb(112, 112, 206), 90f)) using (var u = new Pen(t, 1.4f * E)) { g.DrawPath(s, a); g.DrawPath(u, b); }
        }
        public void Panneau(float x, float y, float l, float h, Color c)
        {
            using (var p = Coins(R(x, y, l, h), 5)) using (var b = new LinearGradientBrush(R(x, y - 1, l, h + 2), Color.FromArgb(206, c), Color.FromArgb(222, (int)(c.R * .74), (int)(c.G * .74), (int)(c.B * .74)), 90f)) g.FillPath(b, p); Cadre(x, y, l, h);
        }
        Font Police(float t) { return new Font(police, t * E, GraphicsUnit.Pixel); }
        static readonly StringFormat Serre = new StringFormat(StringFormat.GenericTypographic) { FormatFlags = StringFormatFlags.NoWrap | StringFormatFlags.MeasureTrailingSpaces };
        float Large(string s, float t) { using (var f = Police(t)) return g.MeasureString(s, f, PointF.Empty, Serre).Width / E; }
        void Txt(string s, float x, float y, float t, Color c, char al = 'g')
        {
            using (var f = Police(t)) { float l = al == 'g' ? 0 : Large(s, t); x -= al == 'c' ? l / 2 : l; using (var o = new SolidBrush(Color.FromArgb(200, 0, 0, 10))) g.DrawString(s, f, o, (x + 1.3f) * E, (y + 1.5f) * E, Serre); using (var b = new SolidBrush(c)) g.DrawString(s, f, b, x * E, y * E, Serre); }
        }
        float Plie(string s, float x, float y, float l, float t, Color c, float pas = 0)
        {
            if (pas == 0) pas = t * 1.24f; foreach (var par in s.Split('\n')) { var li = ""; foreach (var m in par.Split(' ')) { if (li != "" && Large(li + " " + m, t) > l) { Txt(li, x, y, t, c); y += pas; li = m; } else li = li == "" ? m : li + " " + m; } Txt(li, x, y, t, c); y += pas; } return y;
        }
        string Court(string s, float t, float l) { if (Large(s, t) <= l) return s; int k = 3; while (k < s.Length - 6 && Large(s.Substring(0, 3) + "..." + s.Substring(k), t) > l) k++; return s.Substring(0, 3) + "..." + s.Substring(k); }
        void Boule(float x, float y, float r, bool vive)
        {
            using (var p = new GraphicsPath()) { p.AddEllipse(R(x - r, y - r, 2 * r, 2 * r)); using (var b = new PathGradientBrush(p) { CenterPoint = new PointF((x - r * .35f) * E, (y - r * .4f) * E), CenterColor = vive ? Color.FromArgb(255, 252, 214) : Color.FromArgb(150, 150, 160), SurroundColors = new[] { vive ? Color.FromArgb(196, 134, 8) : Color.FromArgb(48, 48, 60) } }) g.FillPath(b, p); }
        }
        void Titre(string s) { float l = Large(s, 27) + 34, x = PX + PL / 2 - l / 2; using (var p = Coins(R(x, 34, l, 44), 4)) using (var b = new SolidBrush(Color.FromArgb(236, 8, 8, 16))) g.FillPath(b, p); Cadre(x, 34, l, 44, 4); using (var q = new Pen(Color.FromArgb(150, 150, 190), E)) g.DrawRectangle(q, (x + 6) * E, 40 * E, (l - 12) * E, 32 * E); Txt(s, PX + PL / 2, 41.5f, 27, Blanc, 'c'); }
        protected override void OnPaint(PaintEventArgs e)
        {
            g = e.Graphics; g.DrawImageUnscaled(fond, 0, 0); g.SmoothingMode = SmoothingMode.AntiAlias; g.InterpolationMode = InterpolationMode.HighQualityBicubic; g.PixelOffsetMode = PixelOffsetMode.HighQuality; g.TextRenderingHint = TextRenderingHint.AntiAlias;
            if (jaquette != null)
            {
                float l = 300, h = l * jaquette.Height / jaquette.Width, x = 620, y = 100; if (h > 380) { l *= 380 / h; h = 380; x = 770 - l / 2; }
                using (var o = new SolidBrush(Color.FromArgb(150, 0, 0, 8))) g.FillRectangle(o, R(x + 6, y + 8, l, h)); g.DrawImage(jaquette, R(x, y, l, h)); Cadre(x - 3, y - 3, l + 6, h + 6, 3); Txt(Jeu.Nom, 770, y + h + 16, 24, Blanc, 'c'); Txt(Jeu.Suite + ", native PC port", 770, y + h + 45, 17, Color.FromArgb(178, 182, 226), 'c');
            }
            g.DrawImage(equipe, R(856, 532, 80, 80f * equipe.Height / equipe.Width)); Txt("v" + Jeu.Version, 620, 566, 15, Terne);
            if (dessin != null) dessin();
            for (int i = 0; i < C.Count; i++)
            {
                var c = C[i]; bool la = i == Pris && !c.Eteint; float t = c.Bouton ? 24 : 25;
                if (c.Bouton) { using (var p = Coins(R(c.X, c.Y, c.L, c.H), 4)) using (var b = new SolidBrush(Color.FromArgb(236, Violet))) g.FillPath(b, p); Cadre(c.X, c.Y, c.L, c.H, 4); }
                if (la) using (var b = new SolidBrush(Color.FromArgb(226, Curseur))) g.FillRectangle(b, c.Bouton ? R(c.X + 6, c.Y + 6, c.L - 12, c.H - 12) : R(c.X, c.Y, c.L, c.H));
                var co = c.Eteint ? Terne : Blanc; float ty = c.Y + (c.H - t * 1.2f) / 2 + 2.5f;
                if (c.Al == 'c') Txt(c.Texte, c.X + c.L / 2, ty, t, co, 'c'); else { Txt(c.Texte, c.X + 14, ty, t, co); if (c.Valeur != null) { float dispo = c.L - Large(c.Texte, t) - 52; Txt(Court(c.Valeur, 20, dispo), c.X + c.L - 14, c.Y + (c.H - 24) / 2, 20, la ? Jaune : Color.FromArgb(200, 232, 214), 'd'); } if (c.Coche) { Boule(c.X + c.L - 24, c.Y + c.H / 2, 8, bureau); Txt(bureau ? "Yes" : "No", c.X + c.L - 42, c.Y + (c.H - 24) / 2, 20, la ? Jaune : Blanc, 'd'); } }
            }
        }

        // ---------- commandes
        public void Son(string n) { if (Muet) return; try { SoundPlayer s; if (!sons.TryGetValue(n, out s)) { var r = Outils.Res(n + ".wav"); if (r == null) return; sons[n] = s = new SoundPlayer(r); s.Load(); } s.Play(); } catch (Exception) { } }
        int Sous(Point p) { return C.FindIndex(c => !c.Eteint && R(c.X, c.Y, c.L, c.H).Contains(p)); }
        void Aller(int k) { if (k < 0 || k == Pris) return; Pris = k; Son("curseur"); Invalidate(); }
        void Faire(int k) { if (k < 0 || k >= C.Count || C[k].Eteint) return; Pris = k; Son("valider"); C[k].Fait(); }
        protected override void OnMouseMove(MouseEventArgs e) { int k = Sous(e.Location); Cursor = k >= 0 ? Cursors.Hand : Cursors.Default; Aller(k); }
        protected override void OnMouseUp(MouseEventArgs e) { if (e.Button == MouseButtons.Left) Faire(Sous(e.Location)); }
        protected override bool ProcessCmdKey(ref Message m, Keys k)
        {
            int s = k == Keys.Down || k == Keys.Right || k == Keys.Tab ? 1 : k == Keys.Up || k == Keys.Left || k == (Keys.Tab | Keys.Shift) ? -1 : 0;
            if (s != 0 && C.Any(c => !c.Eteint)) { int n = Pris; do n = (n + s + C.Count) % C.Count; while (C[n].Eteint); Aller(n); return true; }
            if (k == Keys.Enter || k == Keys.Space) { Faire(Pris); return true; }
            if (k == Keys.Escape && retour != null) { Son("annuler"); retour(); return true; } return base.ProcessCmdKey(ref m, k);
        }
        void Ecran(Action d, Action ret, int pris, params Choix[] L) { dessin = d; retour = ret; C = L.ToList(); Pris = pris; Cursor = Cursors.Default; Invalidate(); }
        static Choix Li(string t, float y, Action f, string v = null) { return new Choix { Texte = t, Valeur = v, Y = y, X = PX + 12, L = PL - 24, Fait = f, Al = v == null ? 'c' : 'g' }; }
        static Choix Bo(string t, float x, float l, float y, Action f) { return new Choix { Texte = t, X = x, L = l, Y = y, H = 50, Fait = f, Bouton = true }; }
        static Choix Seul(string t, Action f) { return Bo(t, PX + PL / 2 - 70, 140, 514, f); }

        // ---------- écrans
        public void Accueil()
        {
            Ecran(() => { Titre("Set Up"); Panneau(PX, 108, PL, 130, Bleu); Panneau(PX, 256, PL, 226, Rouge);
                float y = Plie("You need your own copy of the Japanese Saturn disc (" + Jeu.Produit + "), as .cue + .bin or .chd files.", PX + 22, 270, PL - 44, 22, Blanc) + 10;
                y = Plie("The game is translated and compiled on this PC, straight from your disc. The game itself is not included, and your files are never changed.", PX + 22, y, PL - 44, 19, Color.FromArgb(236, 206, 202)) + 8;
                if (nouvelle != null) { Boule(PX + 30, 460, 6, true); Txt("Version " + nouvelle + " is available on the project page.", PX + 46, 448, 18, Jaune); } },
                null, 0, Li("Choose the disc folder", 122, Fouiller), Li("Project page", 156, () => Ouvrir("https://github.com/" + Jeu.Depot)), Li("Credits and licences", 190, () => { Son("ecran_ouvre"); Credits(Accueil); }), Seul("Exit", Close));
        }
        void Credits(Action ret)
        {
            Ecran(() => { Titre("Credits"); Panneau(PX, 108, PL, 384, Bleu);
                Plie("A port by the Kitsuge Team. AI-assisted, human-directed by a professional software engineer.\nTools: satrecomp by tmcleroy (GPL-3.0), and its reference emulator Ymir by StrikerX3 (GPL-3.0).\nAlso inside: GCC and GNU binutils, Python, SDL 3, libchdr, zlib and Zstandard, under their own licences.\nHD backdrops redrawn with Gemini. AI tools: Claude, with ChatGPT and Codex as consultants.\n" + Jeu.Nom + " belongs to its owners. This free fan project is not affiliated with SEGA, Cave or Victor Interactive Software.", PX + 22, 122, PL - 44, 19.5f, Blanc, 25); },
                ret, 1, Bo("Licences", PX + PL / 2 - 160, 150, 514, () => { try { Directory.CreateDirectory(temporaire); var f = Path.Combine(temporaire, "licences.txt"); using (var s = Outils.Res("licences.txt")) using (var o = File.Create(f)) s.CopyTo(o); Process.Start("notepad.exe", "\"" + f + "\""); } catch (Exception) { } }), Bo("Back", PX + PL / 2 + 10, 150, 514, () => ret()));
        }
        static void Ouvrir(string u) { try { Process.Start(u); } catch (Exception) { } }
        void Fouiller() { var d = Choisir("Choose the folder that holds your disc"); if (d != null) Chercher(d); }
        static string Choisir(string titre) { return Dossiers.Demander(titre); }
        public void Chercher(string d)
        {
            Disque r = null; note = ""; Attente("Reading"); Hors(() => { r = Moteur.Chercher(d, Outil(), stop.Token, n => note = n); }, () => { if (r == null) { Accueil(); return; } disque = r; Son("ecran_ouvre"); Reglages(); }, Accueil);
        }
        string Outil() { Directory.CreateDirectory(temporaire); var f = Path.Combine(temporaire, "fabrique.exe"); if (!File.Exists(f)) using (var s = Outils.Res("fabrique.exe")) using (var o = File.Create(f)) s.CopyTo(o); return f; }
        /// <summary>Facultatif : le BIOS du joueur donne les vrais bruitages de la console au menu des réglages. Le fichier est seulement lu.</summary>
        void Bios(Action<string> fin, Action retour)
        {
            string f; using (var b = new OpenFileDialog { Title = "Choose your Saturn BIOS file", Filter = "Saturn BIOS (*.bin;*.rom)|*.bin;*.rom|All files (*.*)|*.*" }) { if (b.ShowDialog(this) != DialogResult.OK) return; f = b.FileName; }
            bool bon = false; note = Path.GetFileName(f); Attente("Reading", "Reading the menu sounds"); Hors(() => { Moteur.Bruitages(f, Outil(), Path.Combine(temporaire, "sons"), stop.Token); bon = true; }, () => { if (bon) fin(f); else retour(); }, retour);
        }
        void Attente(string titre, string quoi = "Looking for your disc") { Ecran(() => { Titre(titre); Panneau(PX, 200, PL, 120, Vert); Txt(quoi + new string('.', 1 + (int)((DateTime.Now - debut).TotalSeconds * 2) % 3), PX + 24, 220, 25, Blanc); Txt(Court(note ?? "", 18, PL - 60), PX + 24, 262, 18, Color.FromArgb(190, 226, 204)); }, Annuler, 0, Seul("Cancel", Annuler)); }
        public void Reglages(int pris = 3)
        {
            long libre = Outils.PlaceLibre(Ou), besoin = Moteur.Besoin(disque); bool assez = libre > besoin;
            Ecran(() => { Titre("Disc Found"); Panneau(PX, 108, PL, 84, Vert); Boule(PX + 26, 131, 8, true); Txt("Japanese disc recognised", PX + 46, 116, 25, Blanc); Txt(Court(disque.Fichier, 18, PL - 66), PX + 46, 153, 18, Color.FromArgb(190, 226, 204)); Panneau(PX, 208, PL, 168, Bleu); Panneau(PX, 392, PL, 106, Rouge);
                if (!assez) Plie("There is not enough room on this drive: " + Go(besoin) + " needed, " + Go(libre) + " free. Choose another folder.", PX + 22, 404, PL - 44, 21, Jaune);
                else Plie((Moteur.Portable ? "Everything stays in the folder of this program.\n" : "") + "Your disc is copied, then the game is compiled for this PC. It takes one to several minutes.\nAbout " + Go(disque.Taille + (260L << 20)) + " in the end.", PX + 22, 402, PL - 44, 19, Blanc); },
                Accueil, assez ? pris : 0, Li("Install in", 220, () => { var d = Choisir("Choose where to install the game"); if (d != null) { Ou = Moteur.Installe(d) || !Directory.Exists(d) || !Directory.EnumerateFileSystemEntries(d).Any() ? d : Path.Combine(d, Jeu.Dossier); } Reglages(0); }, Ou), new Choix { Texte = "Desktop shortcut", X = PX + 12, L = PL - 24, Y = 256, Al = 'g', Coche = true, Fait = () => { bureau = !bureau; Invalidate(); } }, Li("Saturn BIOS, for the real menu sounds", 292, () => { if (bios != null) { bios = null; Reglages(2); } else Bios(f => { bios = f; Son("ecran_ouvre"); Reglages(); }, () => Reglages(2)); }, bios == null ? "Optional" : Path.GetFileName(bios)), new Choix { Texte = "Install", X = PX + 12, L = PL - 24, Y = 330, Eteint = !assez, Fait = Installer }, Seul("Back", Accueil));
            if (Moteur.Portable) { C.RemoveRange(0, 2); C[0].Y = 228; C[1].Y = 278; C[1].Texte = "Build the game"; Pris = C[1].Eteint ? 2 : 1; }
        }
        static string Go(long n) { return n >= 1L << 30 ? (n / 1073741824.0).ToString("0.0", System.Globalization.CultureInfo.InvariantCulture) + " GB" : (n >> 20) + " MB"; }
        void EcranTravail(string titre = "Building")
        {
            Ecran(() => { Titre(titre); Panneau(PX, 108, PL, 384, Rose); double tout = Moteur.Poids.Take(etape).Sum() + Moteur.Poids[etape] * part;
                for (int i = 0; i < Moteur.Etapes.Length; i++) { float y = 128 + i * 46; Boule(PX + 32, y + 15, 8, i < etape || i == etape && (int)((DateTime.Now - debut).TotalSeconds * 2.4) % 2 == 0); Txt(Moteur.Etapes[i], PX + 54, y, 24, i <= etape ? Blanc : Color.FromArgb(206, 146, 180)); if (i == etape) Txt((int)(part * 100) + " %", PX + PL - 24, y + 2, 21, Jaune, 'd'); }
                const int N = 30; float l = (PL - 48) / N; for (int i = 0; i < N; i++) { bool plein = i < tout * N; using (var b = new LinearGradientBrush(R(0, 379, 1, 30), plein ? Color.FromArgb(255, 238, 130) : Color.FromArgb(70, 12, 42), plein ? Color.FromArgb(214, 146, 16) : Color.FromArgb(92, 18, 56), 90f)) g.FillRectangle(b, R(PX + 24 + i * l, 380, l - 3, 28)); }
                var t = DateTime.Now - debut; Txt((int)t.TotalMinutes + ":" + t.Seconds.ToString("00"), PX + 24, 424, 21, Blanc); Txt("You can keep using your PC meanwhile.", PX + PL - 24, 426, 18, Color.FromArgb(246, 200, 224), 'd'); },
                Annuler, 0, Seul("Cancel", Annuler));
        }
        public void Installer()
        {
            etape = 0; part = 0; var m = new Moteur { Avance = (e, p) => { if (e >= etape) { etape = e; part = p; } } };
            EcranTravail();
            bool fini = false; Hors(() => { m.Construire(disque, Ou, bureau, stop.Token); if (bios != null) Moteur.PoserBruitages(Path.Combine(temporaire, "sons"), Ou); fini = true; }, () => { if (!fini) { Reglages(); return; } Memoire = Ou; Son("sortie_enregistre"); Pret(false); }, () => Reglages());
        }
        /// <summary>Met à jour le jeu déjà posé, avec sa copie du disque ; les sauvegardes et les réglages restent.</summary>
        void MettreAJour(bool jouer)
        {
            etape = 0; part = 0; var m = new Moteur { Avance = (e, p) => { if (e >= etape) { etape = e; part = p; } } }; bool lnk = File.Exists(Path.Combine(Moteur.Bureau, Jeu.Dossier + ".lnk"));
            EcranTravail("Updating");
            bool fini = false; Hors(() => { Moteur.AttendreFermeture(Ou, stop.Token); m.Construire(null, Ou, lnk, stop.Token); fini = true; }, () => { if (!fini) { Pret(true); return; } Memoire = Ou; Son("sortie_enregistre"); Pret(false); if (jouer) Jouer(false); }, () => Pret(true));
        }
        public bool Lancer; // (la version portable lance elle-même le jeu, et attend qu'il se ferme)
        void Jouer(bool deja) { if (Moteur.Portable) { Lancer = true; Close(); return; } try { Process.Start(new ProcessStartInfo(Path.Combine(Ou, Jeu.Exe), Moteur.Arguments(Ou)) { WorkingDirectory = Ou, UseShellExecute = false }); Close(); } catch (Exception) { Dire("Windows could not start the game.", () => Pret(deja)); } }
        public void Pret(bool deja)
        {
            bool vieille = deja && Moteur.Perimee(Ou);
            Ecran(() => { Titre(vieille ? "Update" : deja ? "Installed" : "Ready"); Panneau(PX, 108, PL, 204, Bleu); Panneau(PX, 328, PL, 164, Vert); Txt(Court(Ou, 18, PL - 44), PX + 22, 338, 18, Color.FromArgb(190, 226, 204));
                float y = Plie("In the game, hold Select for one second (or press F1) for the settings. F11 switches full screen.\nA gamepad is recommended.", PX + 22, 364, PL - 44, 20, Blanc); if (nouvelle != null) { Boule(PX + 30, 474, 6, true); Txt("Version " + nouvelle + " is available on the project page.", PX + 46, 462, 18, Jaune); } },
                null, 0, vieille ? Li("Update to version " + Jeu.Version, 122, () => MettreAJour(false)) : Li("Play", 122, () => Jouer(deja)), Li("Open the folder", 156, () => Ouvrir(Ou)), Li(deja ? "Install again" : "Project page", 190, () => { if (deja) { Accueil(); retour = () => Pret(true); } else Ouvrir("https://github.com/" + Jeu.Depot); }), Li(Moteur.ABruitages(Ou) ? "Saturn BIOS menu sounds: installed" : "Add the real menu sounds from a Saturn BIOS", 224, () => Bios(f => { try { Moteur.PoserBruitages(Path.Combine(temporaire, "sons"), Ou); Dire("The real Saturn menu sounds are in place.\nUpdates keep them.", () => Pret(deja)); } catch (Exception x) { Dire(Message(x), () => Pret(deja)); } }, () => Pret(deja))), Li("Remove the game", 258, () => Demander("Remove the game from this PC?\nYour saves are kept.", () => { try { Moteur.Retirer(Ou); Memoire = null; Dire("The game was removed." + (Directory.Exists(Ou) ? "\nYour saves are still in its folder." : ""), Accueil); Ou = Defaut; } catch (Souci x) { Dire(x.Message, () => Pret(true)); } }, () => Pret(deja))), Seul("Exit", Close));
            if (Moteur.Portable) { C.RemoveAll(c => c.Texte == "Remove the game"); var i = C.Find(c => c.Texte == "Install again"); if (i != null) i.Texte = "Build again"; }
        }
        public void Demander(string s, Action oui, Action non) { Son("question"); Ecran(() => { Panneau(PX, 170, PL, 210, Olive); Plie(s, PX + 24, 188, PL - 48, 26, Blanc); }, non, 1, new Choix { Texte = "Yes", X = PX + 110, L = 90, Y = 328, Fait = oui }, new Choix { Texte = "No", X = PX + PL - 200, L = 90, Y = 328, Fait = non }); }
        public string Dernier; public void Dire(string s, Action suite) { Dernier = s; Son("question"); Ecran(() => { Panneau(PX, 150, PL, 250, Olive); Plie(s, PX + 24, 168, PL - 48, 23, Blanc); }, suite, 0, new Choix { Texte = "OK", X = PX + PL / 2 - 45, L = 90, Y = 350, Fait = suite }); }

#if ESSAI
        public void Dessine(Graphics x) { OnPaint(new PaintEventArgs(x, ClientRectangle)); }
        public void Fausse(string f, string vrai) { disque = new Disque { Fichier = f, Nom = Path.GetFileName(f) }; disque.Pistes.Add(vrai); }
        public void FauxTravail(int e, double p) { etape = e; part = p; debut = DateTime.Now.AddSeconds(-63); EcranTravail(); }
        public void FauxBios(string f) { bios = f; }
        public void VoirCredits() { Credits(Accueil); }
#endif
        // ---------- travail
        void Annuler() { if (stop != null) stop.Cancel(); }
        public bool Occupe { get { return occupe; } }
        void Hors(Action travail, Action fin, Action echec)
        {
            if (occupe) return; occupe = true; debut = DateTime.Now; stop = new CancellationTokenSource(); tic.Start(); SetThreadExecutionState(0x80000001);
            Task.Run(() => { Exception x = null; try { travail(); } catch (Exception e) { x = e; }
                try { BeginInvoke((Action)(() => { occupe = false; tic.Stop(); SetThreadExecutionState(0x80000000); if (fermer) { Close(); return; } if (x == null || x is OperationCanceledException) fin(); else Dire(Message(x), echec); })); } catch (InvalidOperationException) { } });
        }
        [DllImport("kernel32.dll")] static extern uint SetThreadExecutionState(uint e);
        static string Message(Exception x) { if (x is Souci) return x.Message; if (x is UnauthorizedAccessException) return "Windows refuses to write in this folder.\nChoose another one."; if (x is IOException) return "A file could not be read or written.\n" + x.Message; if (x is System.ComponentModel.Win32Exception) return "Windows or an antivirus blocked one of the tools.\n" + x.Message; return "Unexpected problem: " + x.GetType().Name + "\n" + x.Message; }
        bool fermer; void Quitter(object o, FormClosingEventArgs e) { if (occupe) { e.Cancel = true; fermer = true; Annuler(); } else if (!Muet) Outils.ToutArreter(); }
        /// <summary>Demande à GitHub s'il existe une version plus récente. N'envoie rien sur le joueur.</summary>
        void ChercherVersion()
        {
            Task.Run(() => { try { ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12; string j; using (var w = new WebClient { Encoding = Encoding.UTF8 }) { w.Headers.Add("User-Agent", "saturn-recomp-installer"); j = w.DownloadString("https://api.github.com/repos/" + Jeu.Depot + "/releases/latest"); }
                Version a, b; if (Version.TryParse(Regex.Match(j, "\"tag_name\"\\s*:\\s*\"v?([\\d.]+)\"").Groups[1].Value, out a) && Version.TryParse(Jeu.Version, out b) && a > b) BeginInvoke((Action)(() => { nouvelle = a.ToString(); Invalidate(); })); } catch (Exception) { } });
        }
    }
    /// <summary>Le choix de dossier de Windows (celui de l'Explorateur).</summary>
    static class Dossiers
    {
        [ComImport, Guid("DC1C5A9C-E88A-4dde-A5A1-60F82A20AEF7")] class Dialogue { }
        [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("42f85136-db7e-439c-85f1-e4075d135fc8")]
        interface IDialogue { [PreserveSig] int Show(IntPtr p); void a(uint c, IntPtr f); void b(uint i); void c(out uint i); void d(IntPtr e, out uint k); void e(uint k); void SetOptions(uint o); void GetOptions(out uint o); void f(IElement s); void SetFolder(IElement s); void h(out IElement s); void i(out IElement s); void j([MarshalAs(UnmanagedType.LPWStr)] string s); void k(out IntPtr s); void SetTitle([MarshalAs(UnmanagedType.LPWStr)] string s); void m([MarshalAs(UnmanagedType.LPWStr)] string s); void n([MarshalAs(UnmanagedType.LPWStr)] string s); void GetResult(out IElement s); }
        [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE")]
        interface IElement { void a(IntPtr p, ref Guid b, ref Guid r, out IntPtr v); void b(out IElement s); void GetDisplayName(uint n, out IntPtr s); }
        public static string Demander(string titre)
        {
            var d = (IDialogue)new Dialogue(); uint o; d.GetOptions(out o); d.SetOptions(o | 0x20 | 0x40); d.SetTitle(titre); var f = Form.ActiveForm; if (d.Show(f == null ? IntPtr.Zero : f.Handle) != 0) return null;
            IElement r; d.GetResult(out r); IntPtr s; r.GetDisplayName(0x80058000, out s); var t = Marshal.PtrToStringUni(s); Marshal.FreeCoTaskMem(s); return t;
        }
    }
}
