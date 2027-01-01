// Décodeur LZMA (format « alone »), écrit d'après la spécification publique d'Igor Pavlov. Le résultat sert lui-même de dictionnaire.
using System; using System.IO;
namespace Kitsuge
{
    public static class Lzma
    {
        class D
        {
            readonly byte[] b; int p; uint plage = 0xFFFFFFFF, code; int fin;
            public D(byte[] b, int p, int fin) { this.b = b; this.p = p + 1; this.fin = fin; for (int i = 0; i < 4; i++) code = code << 8 | Lu(); }
            byte Lu() { if (p >= fin) throw new InvalidDataException("données compressées tronquées"); return b[p++]; }
            public int Bit(ushort[] P, int i)
            {
                uint v = P[i], s = (plage >> 11) * v; int r;
                if (code < s) { plage = s; P[i] = (ushort)(v + (2048 - v >> 5)); r = 0; }
                else { plage -= s; code -= s; P[i] = (ushort)(v - (v >> 5)); r = 1; }
                if (plage < 1 << 24) { plage <<= 8; code = code << 8 | Lu(); }
                return r;
            }
            public int Direct(int n)
            {
                int r = 0; while (n-- > 0) { plage >>= 1; int t = code >= plage ? 1 : 0; if (t == 1) code -= plage; r = r << 1 | t; if (plage < 1 << 24) { plage <<= 8; code = code << 8 | Lu(); } }
                return r;
            }
            public int Arbre(ushort[] P, int o, int n) { int m = 1; for (int i = 0; i < n; i++) m = m << 1 | Bit(P, o + m); return m - (1 << n); }
            public int Inverse(ushort[] P, int o, int n) { int m = 1, r = 0; for (int i = 0; i < n; i++) { int t = Bit(P, o + m); m = m << 1 | t; r |= t << i; } return r; }
        }
        static ushort[] N(int n) { var r = new ushort[n]; for (int i = 0; i < n; i++) r[i] = 1024; return r; }
        static int Longueur(D d, ushort[] c, ushort[] bas, ushort[] moy, ushort[] haut, int ps)
        {
            if (d.Bit(c, 0) == 0) return d.Arbre(bas, ps << 3, 3);
            if (d.Bit(c, 1) == 0) return 8 + d.Arbre(moy, ps << 3, 3);
            return 16 + d.Arbre(haut, 0, 8);
        }
        public static byte[] Dec(byte[] s) { return Dec(s, 0, s.Length); }
        public static byte[] Dec(byte[] s, int o, int n)
        {
            int prop = s[o], lc = prop % 9, lp = prop / 9 % 5, pb = prop / 45; long taille = BitConverter.ToInt64(s, o + 5);
            var d = new D(s, o + 13, o + n); if (taille < 0 || taille > 1 << 30) throw new InvalidDataException("taille inconnue");
            var r = new byte[taille]; int p = 0, etat = 0, r0 = 0, r1 = 0, r2 = 0, r3 = 0, mlp = (1 << lp) - 1, mpb = (1 << pb) - 1;
            var lit = N(0x300 << lc + lp); var estM = N(192); var rep = N(12); var rep0 = N(12); var rep1 = N(12); var rep2 = N(12); var rep0L = N(192);
            var slot = N(4 * 64); var pos = N(128); var align = N(16);
            ushort[] a0 = N(2), a1 = N(128), a2 = N(128), a3 = N(256), b0 = N(2), b1 = N(128), b2 = N(128), b3 = N(256);
            while (p < r.Length)
            {
                int ps = p & mpb;
                if (d.Bit(estM, etat << 4 | ps) == 0)
                {
                    int prec = p > 0 ? r[p - 1] : 0, q = 0x300 * (((p & mlp) << lc) + (prec >> 8 - lc)), m = 1;
                    if (etat >= 7) { int c = r[p - r0 - 1]; do { int t = c >> 7 & 1; c <<= 1; int k = d.Bit(lit, q + (1 + t << 8) + m); m = m << 1 | k; if (t != k) break; } while (m < 256); }
                    while (m < 256) m = m << 1 | d.Bit(lit, q + m);
                    r[p++] = (byte)m; etat = etat < 4 ? 0 : etat < 10 ? etat - 3 : etat - 6; continue;
                }
                int l;
                if (d.Bit(rep, etat) == 1)
                {
                    if (d.Bit(rep0, etat) == 0)
                    {
                        if (d.Bit(rep0L, etat << 4 | ps) == 0) { etat = etat < 7 ? 9 : 11; r[p] = r[p - r0 - 1]; p++; continue; }
                    }
                    else
                    {
                        int x; if (d.Bit(rep1, etat) == 0) x = r1; else { if (d.Bit(rep2, etat) == 0) x = r2; else { x = r3; r3 = r2; } r2 = r1; }
                        r1 = r0; r0 = x;
                    }
                    l = Longueur(d, b0, b1, b2, b3, ps); etat = etat < 7 ? 8 : 11;
                }
                else
                {
                    r3 = r2; r2 = r1; r1 = r0; l = Longueur(d, a0, a1, a2, a3, ps); etat = etat < 7 ? 7 : 10;
                    int sl = d.Arbre(slot, Math.Min(l, 3) << 6, 6);
                    if (sl < 4) r0 = sl;
                    else
                    {
                        int k = (sl >> 1) - 1; r0 = (2 | sl & 1) << k;
                        if (sl < 14) r0 += d.Inverse(pos, r0 - sl, k); else { r0 += d.Direct(k - 4) << 4; r0 += d.Inverse(align, 0, 4); }
                    }
                    if (r0 == -1) break;
                }
                l += 2; if (r0 < 0 || r0 >= p || p + l > r.Length) throw new InvalidDataException("données compressées abîmées");
                for (int i = 0; i < l; i++, p++) r[p] = r[p - r0 - 1];
            }
            if (p != r.Length) throw new InvalidDataException("données compressées incomplètes"); return r;
        }
    }
}
