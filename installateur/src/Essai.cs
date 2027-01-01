// Essai.cs : captures des écrans et installation complète sans rien toucher à la main (jamais distribué)
using System; using System.Drawing; using System.IO; using System.Threading; using System.Windows.Forms;
namespace Kitsuge { static class Essai { [STAThread] static int Main(string[] a)
{
    Application.EnableVisualStyles(); if (a[0] == "images") { var f = new Fenetre(1.5f) { Muet = true }; int n = 0; Action<string> prend = t => { using (var b = new Bitmap(f.ClientSize.Width, f.ClientSize.Height)) { using (var g = Graphics.FromImage(b)) f.Dessine(g); b.Save(Path.Combine(a[1], (++n).ToString("00") + "_" + t + ".png")); } };
        f.Ou = @"C:\Users\Player\Games\" + Jeu.Dossier; f.Accueil(); prend("accueil"); f.Fausse(@"D:\Saturn\Steep Slope Sliders (Japan)\Steep Slope Sliders (Japan).cue", a[2]); f.Reglages(); prend("disque"); f.FauxBios(@"D:\Saturn\BIOS\saturn_bios.bin"); f.Reglages(); prend("bios"); f.FauxTravail(3, .46); prend("construction"); f.Pret(false); prend("pret"); f.Demander("Remove the game from this PC?\nYour saves are kept.", () => { }, () => { }); prend("question"); f.Dire("This is another version of the game.\nThe Japanese disc is needed (" + Jeu.Produit + ").", () => { }); prend("message"); f.VoirCredits(); prend("credits"); if (a.Length > 3) { f.Ou = a[3]; f.Pret(true); prend("mise_a_jour"); } return 0; }
    var stop = new CancellationTokenSource(); if (a.Length > 4) stop.CancelAfter(int.Parse(a[4])); var t0 = DateTime.Now; int e0 = -1; Moteur.Bureau = a[3];
    try
    {
        if (a[0] == "maj") { new Moteur { Avance = (e, p) => { if (e != e0) { e0 = e; Console.WriteLine((int)(DateTime.Now - t0).TotalSeconds + " s : " + Moteur.Etapes[e]); } } }.Construire(null, a[2], File.Exists(Path.Combine(a[3], Jeu.Dossier + ".lnk")), stop.Token); Console.WriteLine((int)(DateTime.Now - t0).TotalSeconds + " s : fini"); return 0; }
        var o = Path.Combine(a[3], "fabrique.exe"); using (var s = Outils.Res("fabrique.exe")) using (var x = File.Create(o)) s.CopyTo(x); var d = a[0] == "sons" ? null : Moteur.Chercher(a[1], o, stop.Token, n => { }); if (a[0] == "sons") { var v = Path.Combine(a[3], "sons"); Moteur.Bruitages(a[5], o, v, stop.Token); Moteur.PoserBruitages(v, a[2]); Console.WriteLine("sons poses " + Moteur.ABruitages(a[2])); return 0; } Console.WriteLine("disque : " + d.Nom + " " + (d.Taille >> 20) + " Mo"); if (a[0] == "cherche") return 0;
        new Moteur { Avance = (e, p) => { if (e != e0) { e0 = e; Console.WriteLine((int)(DateTime.Now - t0).TotalSeconds + " s : " + Moteur.Etapes[e]); } } }.Construire(d, a[2], true, stop.Token); Console.WriteLine((int)(DateTime.Now - t0).TotalSeconds + " s : fini");
        if (a[0] == "retire") { Moteur.Retirer(a[2]); Console.WriteLine("retire"); } return 0;
    }
    catch (OperationCanceledException) { Console.WriteLine("annule"); return 2; } catch (Souci x) { Console.WriteLine("souci : " + x.Message.Replace("\n", " / ")); return 1; }
} } }
