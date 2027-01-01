// Jeu.cs : tout ce qui est propre à ce jeu. Le reste (Fenetre, Moteur, Outils) sert à toutes nos recompilations Saturn.
namespace Kitsuge
{
    static class Jeu
    {
        public const string Nom = "Steep Slope Sliders", Suite = "HD Recomp", Version = "1.0.7", Exe = "steepslopesliders.exe", Dossier = "Steep Slope Sliders HD Recomp",
            Produit = "T-9112G", Cherche = "steep", Depot = "kitsugeteam/steep-slope-sliders-hd-recomp",
            Arrets = "0600F99E 0600FCFA 060156E2 0600A95E 0600A9E6 0600D01C 0600B57E 0600B94A 06017480 060175C6 060055B6 06019A6E 06016CF4 0600B44C 0600B472 0600AD8A",
            Lancement = "--disc \"disc\\{0}\" --backup \"saves\\steepslopesliders.bak\" --settings \"saves\\settings.ini\" --video gpu --fullscreen --widescreen",
            Reglages = "[features]\r\npreset = enhanced\r\n", Sauvegarde = "saves\\settings.ini";
        public const string Empreinte = "@EMPREINTE@"; // du programme construit : le même sur tous les PC
    }
}
