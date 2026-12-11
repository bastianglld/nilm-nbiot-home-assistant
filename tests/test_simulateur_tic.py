"""Tests du simulateur TIC (firmware/tic/simulateur_tic.py), sans port série."""
import datetime as dt
import random
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "firmware" / "tic"))
import simulateur_tic as tic  # noqa: E402

T = dt.datetime(2025, 1, 21, 18, 30, 0)


class SommeControle(unittest.TestCase):
    def test_exemple_historique_connu(self):
        # groupe historique classique « IINST 002 Y »
        self.assertEqual(tic.groupe_historique("IINST", "002"), b"\nIINST 002 Y\r")

    def test_standard_inclut_la_derniere_tabulation(self):
        g = tic.groupe_standard("SINSTS", "00712")
        corps = b"SINSTS\t00712\t"
        self.assertEqual(g, b"\n" + corps + tic.somme_controle(corps) + b"\r")

    def test_parite_8n1(self):
        # 'A' = 0x41 a deux bits à 1 : parité paire 0 ; 'C' = 0x43 en a trois : bit 7 à 1
        self.assertEqual(tic.ajouter_parite_8n1(b"AC"), bytes([0x41, 0xC3]))


class AllerRetour(unittest.TestCase):
    def verifier(self, mode, offre, cle_p):
        cpt = tic.Compteur(mode=mode, offre=offre, couleur="ROUGE" if offre == "tempo" else None,
                           demain="BLANC" if offre == "tempo" else None)
        flux = cpt.trame(T, 912, 231) + cpt.trame(T, 2500, 229)
        trames = tic.decouper_trames(tic.ajouter_parite_8n1(flux))
        self.assertEqual(len(trames), 2)
        for tr, p in zip(trames, (912, 2500)):
            self.assertEqual(tic.detecter_mode(tr), mode)
            res = tic.decoder_trame(tr, mode)
            self.assertEqual(res["erreurs"], [])
            self.assertEqual(int(res["valeurs"][cle_p]), p)
        return res["valeurs"]

    def test_standard_tempo(self):
        v = self.verifier("standard", "tempo", "SINSTS")
        stge = int(v["STGE"], 16)
        self.assertEqual((stge >> 24) & 3, 3)        # aujourd'hui rouge
        self.assertEqual((stge >> 26) & 3, 2)        # demain blanc
        self.assertEqual(v["LTARF"].strip(), "HP ROUGE")
        self.assertEqual(v["DATE"][0], "H250121183000")

    def test_historique_hphc(self):
        v = self.verifier("historique", "hphc", "PAPP")
        self.assertEqual(v["PTEC"], "HP..")
        self.assertEqual(v["IINST"], "011")

    def test_historique_tempo(self):
        v = self.verifier("historique", "tempo", "PAPP")
        self.assertEqual(v["PTEC"], "HPJR")
        self.assertEqual(v["DEMAIN"], "BLAN")


class Erreurs(unittest.TestCase):
    def test_trames_abimees_detectees(self):
        rng = random.Random(3)
        cpt = tic.Compteur(mode="standard", offre="base")
        for _ in range(50):
            trame, quoi = tic.abimer(cpt.trame(T, 500, 230), rng)
            trames = tic.decouper_trames(trame)
            if quoi in ("trame interrompue", "ETX manquant"):
                self.assertEqual(trames, [], quoi)
            else:
                self.assertTrue(tic.decoder_trame(trames[0], "standard")["erreurs"], quoi)


class Index(unittest.TestCase):
    def test_index_augmente_selon_le_poste(self):
        cpt = tic.Compteur(offre="hphc")
        hc0, hp0 = cpt.index_wh["hc"], cpt.index_wh["hp"]
        cpt.avancer(1000, 3600, dt.datetime(2025, 1, 21, 23, 0))   # 1 h à 1 000 VA en heures creuses
        self.assertAlmostEqual(cpt.index_wh["hc"] - hc0, 900)      # cos phi 0,9
        self.assertEqual(cpt.index_wh["hp"], hp0)


if __name__ == "__main__":
    unittest.main()


class RejeuUKDALE(unittest.TestCase):
    """Journée UK-DALE rejouée à une autre date (--date) et passage de minuit (journée complète en temps réel)."""

    @classmethod
    def setUpClass(cls):
        import tempfile
        cls.maison = Path(tempfile.mkdtemp())
        (cls.maison / "labels.dat").write_text("1 aggregate\n2 fridge\n")
        debut = dt.datetime(2014, 1, 14, tzinfo=dt.timezone.utc).timestamp()
        lignes = []
        for jour, va in ((0, 300), (1, 1200)):                    # 14 janvier à 300 VA, 15 janvier à 1 200 VA
            for minute in range(0, 1440, 10):
                lignes.append(f"{debut + jour * 86400 + minute * 60:.0f} {va}")
        (cls.maison / "channel_1.dat").write_text("\n".join(lignes) + "\n")

    def envoyer(self, *options):
        import subprocess
        import tempfile
        sortie = Path(tempfile.mkdtemp()) / "trames.bin"
        subprocess.run([sys.executable, str(Path(tic.__file__)), "envoyer", "--sortie", str(sortie),
                        "--ukdale", str(self.maison), *options], check=True, capture_output=True)
        res = [tic.decoder_trame(tr, "standard") for tr in tic.decouper_trames(sortie.read_bytes())]
        return [(r["valeurs"]["DATE"][0], int(r["valeurs"]["SINSTS"])) for r in res]

    def test_date_du_planning_heure_et_conso_de_ukdale(self):
        trames = self.envoyer("--jour", "2014-01-14", "--heure", "23:58:00", "--date", "2026-12-11",
                              "--accel", "60", "--nb", "4")
        self.assertEqual([d for d, _ in trames],
                         ["H261211235800", "H261211235900", "H261212000000", "H261212000100"])
        # après minuit : les données du 15 janvier, pas le début du 14
        self.assertEqual([p for _, p in trames], [300, 300, 1200, 1200])

    def test_sans_date_celle_des_donnees(self):
        trames = self.envoyer("--jour", "2014-01-15", "--accel", "60", "--nb", "2")
        self.assertEqual([d for d, _ in trames], ["H140115000000", "H140115000100"])
        self.assertEqual([p for _, p in trames], [1200, 1200])

    def test_dernier_jour_charge_reprend_au_debut(self):
        trames = self.envoyer("--jour", "2014-01-15", "--heure", "23:59:00", "--accel", "60", "--nb", "2")
        self.assertEqual([p for _, p in trames], [1200, 1200])    # pas de 16 janvier : retour au 15
