"""Compile le pilotage de la carte (firmware/pilotage) et vérifie le décodage du planning de l'EMS
(mêmes messages que flexibilite/ems_serveur.py), les ordres de Home Assistant et le secours."""
import ctypes
import datetime as dt
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np

RACINE = Path(__file__).resolve().parents[1]
DOSSIER = RACINE / "firmware" / "pilotage"
sys.path.insert(0, str(RACINE / "flexibilite"))
import ems_serveur as ems  # noqa: E402

PLAN, ORDRE, REPETE, IGNORE, ERREUR = 1, 2, 3, 0, -1
CE, CHAUFFAGE = 0, 1
SECOURS, O_PLAN, O_ORDRE = 0, 1, 2


def minute(t: dt.datetime) -> int:
    """Minute locale depuis le 1er janvier 2000, comme nilm_minute_horodate."""
    return int((t - dt.datetime(2000, 1, 1)).total_seconds() // 60)


class PlanDecode(ctypes.Structure):
    _fields_ = [("valide", ctypes.c_uint8), ("jour", ctypes.c_uint8), ("mois", ctypes.c_uint8),
                ("couleur", ctypes.c_char), ("chauffe_eau", ctypes.c_uint32), ("batterie", ctypes.c_uint64),
                ("depart_lave_linge", ctypes.c_uint8), ("depart_lave_vaisselle", ctypes.c_uint8)]


@unittest.skipUnless(shutil.which("gcc"), "gcc absent")
class Pilotage(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        so = Path(tempfile.mkdtemp()) / "libpilotage.so"
        subprocess.run(["gcc", "-Wall", "-Wextra", "-Werror", "-std=c11", "-O2", "-shared", "-fPIC", "-o", str(so),
                        str(DOSSIER / "pilotage.c"), str(DOSSIER / "batterie_virtuelle.c"), str(DOSSIER / "test_pc.c")], check=True)
        cls.lib = lib = ctypes.CDLL(str(so))
        lib.pl_taille.restype = ctypes.c_size_t
        lib.pilotage_message.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int32]
        lib.pilotage_evaluer.argtypes = [ctypes.c_void_p, ctypes.c_int32]
        lib.pilotage_evaluer.restype = ctypes.c_uint32
        lib.pilotage_decoder_plan.argtypes = [ctypes.c_char_p, ctypes.POINTER(PlanDecode)]
        lib.pilotage_date.argtypes = [ctypes.c_int32] + [ctypes.POINTER(ctypes.c_int)] * 3
        lib.pl_compteur.restype = ctypes.c_uint32
        lib.pilotage_confirmation.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_size_t,
                                              ctypes.c_char_p, ctypes.c_size_t]

    def nouveau(self):
        p = ctypes.create_string_buffer(self.lib.pl_taille())
        self.lib.pilotage_init(p)
        return p

    def msg(self, p, topic, m, t):
        return self.lib.pilotage_message(p, topic.encode(), m.encode(), minute(t))

    def etat(self, p, t):
        self.lib.pilotage_evaluer(p, minute(t))
        return self.lib.pl_etat(p, CE), self.lib.pl_origine(p, CE), self.lib.pl_batterie(p)

    # ---------------------------------------------------------------- calendrier et décodage
    def test_date(self):
        j, m, h = ctypes.c_int(), ctypes.c_int(), ctypes.c_int()
        t = dt.datetime(2000, 1, 1)
        while t < dt.datetime(2040, 1, 1):
            self.lib.pilotage_date(minute(t), ctypes.byref(j), ctypes.byref(m), ctypes.byref(h))
            self.assertEqual((j.value, m.value, h.value), (t.day, t.month, t.hour), t)
            t += dt.timedelta(hours=37, minutes=13)

    def test_meme_planning_que_l_ems(self):
        """Les plannings de ems_serveur.encoder_plan sont décodés sans perte par la carte."""
        rng = np.random.default_rng(1)
        for _ in range(300):
            jour = dt.date(2026, 1, 1) + dt.timedelta(days=int(rng.integers(0, 365)))
            autor = rng.random(24) < 0.3
            modes = rng.integers(0, 3, 24)
            ll, lv = int(rng.integers(0, 24)), int(rng.integers(0, 24))
            couleur = [None, "BLEU", "BLANC", "ROUGE"][int(rng.integers(0, 4))]
            msg = ems.encoder_plan(str(jour), autor, modes, ll, lv, couleur)
            pl = PlanDecode()
            self.assertEqual(self.lib.pilotage_decoder_plan(msg.encode(), ctypes.byref(pl)), 0, msg)
            self.assertEqual((pl.jour, pl.mois), (jour.day, jour.month))
            self.assertEqual(pl.couleur.decode(), msg[5])
            self.assertEqual([(pl.chauffe_eau >> h) & 1 for h in range(24)], [int(a) for a in autor])
            self.assertEqual([(pl.batterie >> (2 * h)) & 3 for h in range(24)], [int(x) for x in modes])
            self.assertEqual((pl.depart_lave_linge, pl.depart_lave_vaisselle), (ll, lv))

    def test_plannings_rejetes(self):
        bon = "2101;R;000003;0002AAAAA005;22;22"
        pl = PlanDecode()
        self.assertEqual(self.lib.pilotage_decoder_plan((bon + "\r\n").encode(), ctypes.byref(pl)), 0)
        for faux in [bon[:-1], bon + "0", bon.replace(";", ",", 1), "3201" + bon[4:], "2113" + bon[4:],
                     bon[:5] + "X" + bon[6:], bon[:7] + "00000G" + bon[13:], bon[:14] + "00000000000F" + bon[26:],
                     bon[:27] + "24" + bon[29:], ""]:
            self.assertLess(self.lib.pilotage_decoder_plan(faux.encode(), ctypes.byref(pl)), 0, faux)
        p = self.nouveau()
        self.assertEqual(self.msg(p, "nilm/maison/cmd/plan", "n'importe quoi", dt.datetime(2026, 1, 20, 14)), ERREUR)
        self.assertEqual(self.lib.pl_compteur(p, 1), 1)

    # ---------------------------------------------------------------- comportement
    def test_secours_sans_planning(self):
        p = self.nouveau()
        for h, attendu in [(0, 1), (5, 1), (6, 0), (12, 0), (21, 0), (22, 1), (23, 1)]:
            self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, h, 30)), (attendu, SECOURS, 0), h)
        self.lib.pilotage_evaluer(p, minute(dt.datetime(2026, 1, 21, 12)))
        self.assertEqual(self.lib.pl_etat(p, CHAUFFAGE), 1)                  # radiateur autorisé par défaut

    def test_planning_du_jour_et_du_lendemain(self):
        p = self.nouveau()
        # reçu le 20 janvier à 13 h 30 pour le 21 : le 20 reste en secours
        self.assertEqual(self.msg(p, "nilm/maison/cmd/plan", "2101;R;000003;0002AAAAA005;22;22",
                                  dt.datetime(2026, 1, 20, 13, 30)), PLAN)
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 20, 23)), (1, SECOURS, 0))
        # le 21 : chauffe de 0 h à 2 h, batterie en charge de 0 h à 2 h et en décharge de 6 h à 17 h
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 0, 0)), (1, O_PLAN, 1))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 1, 59)), (1, O_PLAN, 1))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 2, 0)), (0, O_PLAN, 0))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 6, 0)), (0, O_PLAN, 2))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 16, 59)), (0, O_PLAN, 2))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 17, 0)), (0, O_PLAN, 0))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 23, 0)), (0, O_PLAN, 0))   # pas de chauffe à 23 h
        # le 22 sans planning : retour au secours
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 0, 30)), (1, SECOURS, 0))
        # deux jours rangés : le plan du 22 arrive le 21, celui du 21 reste utilisé le 21
        self.assertEqual(self.msg(p, "nilm/maison/cmd/plan", "2201;W;FFFFFF;000000000000;03;04",
                                  dt.datetime(2026, 1, 21, 13, 30)), PLAN)
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 14)), (0, O_PLAN, 2))   # toujours le plan du 21
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 14)), (1, O_PLAN, 0))

    def test_ordre_jusqu_au_prochain_changement(self):
        p = self.nouveau()
        self.msg(p, "nilm/maison/cmd/plan", "2101;R;C00003;000000000000;22;22", dt.datetime(2026, 1, 20, 13, 30))
        # plan du 21 : chauffe 0-2 h et 22-24 h ; ordre ON à 10 h 15 -> forcé jusqu'à 22 h (prochain changement)
        t = dt.datetime(2026, 1, 21, 10, 15)
        self.assertEqual(self.etat(p, t), (0, O_PLAN, 0))
        self.assertEqual(self.msg(p, "nilm/maison/cmd/chauffe_eau", "ON", t), ORDRE)
        self.assertEqual(self.etat(p, t), (1, O_ORDRE, 0))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 21, 59)), (1, O_ORDRE, 0))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 21, 22, 0)), (1, O_PLAN, 0))
        # ordre OFF à 23 h -> coupé jusqu'à la fin de la chauffe prévue (le 22 : secours, chauffe jusqu'à 6 h)
        t = dt.datetime(2026, 1, 21, 23, 0)
        self.assertEqual(self.msg(p, "nilm/maison/cmd/chauffe_eau", "OFF", t), ORDRE)
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 5, 59)), (0, O_ORDRE, 0))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 6, 0)), (0, SECOURS, 0))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 22, 0)), (1, SECOURS, 0))
        # le même OFF renvoyé à chaque connexion (retain) ne recoupe pas la chauffe
        self.assertEqual(self.msg(p, "nilm/maison/cmd/chauffe_eau", "OFF\r\n", dt.datetime(2026, 1, 22, 22, 5)), REPETE)
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 22, 6)), (1, SECOURS, 0))

    def test_nouvel_appui_avec_l_heure_meme_ordre(self):
        """11 déc : OFF à 21 h, le planning rallume à 22 h, OFF de nouveau à 22 h 35. Sans l'heure de l'appui, le
        2e OFF était pris pour le retain du 1er et ignoré : le chauffe-eau restait allumé."""
        p = self.nouveau()
        # plan du 22 : chauffe de 0 h à 2 h et de 22 h à 24 h
        self.msg(p, "nilm/maison/cmd/plan", "2201;R;C00003;000000000000;22;22", dt.datetime(2026, 1, 21, 13, 30))
        ce = "nilm/maison/cmd/chauffe_eau"
        self.assertEqual(self.msg(p, ce, "OFF;210000", dt.datetime(2026, 1, 22, 21, 0)), ORDRE)
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 21, 30)), (0, O_ORDRE, 0))
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 22, 0)), (1, O_PLAN, 0))     # le planning rallume
        self.assertEqual(self.msg(p, ce, "OFF;210000\r\n", dt.datetime(2026, 1, 22, 22, 30)), REPETE)   # retain
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 22, 31)), (1, O_PLAN, 0))
        self.assertEqual(self.msg(p, ce, "OFF;223500", dt.datetime(2026, 1, 22, 22, 35)), ORDRE)     # nouvel appui
        self.assertEqual(self.etat(p, dt.datetime(2026, 1, 22, 22, 36)), (0, O_ORDRE, 0))
        # sans l'heure (ancien format, toujours accepté) : un 2e OFF identique reste pris pour le retain
        self.assertEqual(self.msg(p, ce, "OFF", dt.datetime(2026, 1, 22, 22, 40)), ORDRE)
        self.assertEqual(self.msg(p, ce, "OFF", dt.datetime(2026, 1, 22, 22, 45)), REPETE)

    def test_format_des_ordres(self):
        p = self.nouveau()
        t = dt.datetime(2026, 1, 21, 12)
        ce = "nilm/maison/cmd/chauffe_eau"
        for m in ("ON;104512", "OFF;104513", "ON;", "ON;" + "9" * 21):
            self.assertEqual(self.msg(p, ce, m, t), ORDRE, m)
        for m in ("ONX;1", "on;1", ";ON", "OFF " + "9", "ON;" + "9" * 22, ""):
            self.assertEqual(self.msg(p, ce, m, t), ERREUR, m)

    def test_radiateur_suit_le_dernier_ordre(self):
        p = self.nouveau()
        t = dt.datetime(2026, 1, 21, 9)
        self.assertEqual(self.msg(p, "nilm/maison/cmd/chauffage", "OFF", t), ORDRE)
        for k in range(0, 72, 7):
            self.lib.pilotage_evaluer(p, minute(t + dt.timedelta(hours=k)))
            self.assertEqual(self.lib.pl_etat(p, CHAUFFAGE), 0)
        self.assertEqual(self.msg(p, "nilm/maison/cmd/chauffage", "ON", t + dt.timedelta(days=3)), ORDRE)
        self.lib.pilotage_evaluer(p, minute(t + dt.timedelta(days=3)))
        self.assertEqual(self.lib.pl_etat(p, CHAUFFAGE), 1)

    def test_topics_et_confirmations(self):
        p = self.nouveau()
        t = dt.datetime(2026, 1, 21, 12)
        for topic, m in [("nilm/maison/cmd/chauffe_eau/etat", "ON"), ("nilm/maison/etat", "1615;21;48;0;0;310"),
                         ("nilm/maison/cmd/batterie", "ON"), ("autre/cmd/plan", "x")]:
            self.assertEqual(self.msg(p, topic, m, t), IGNORE, topic)
        self.assertEqual(self.msg(p, "nilm/maison/cmd/chauffe_eau", "on", t), ERREUR)
        # 1re évaluation : tous les états sont « nouveaux » (publiés au démarrage), puis plus rien sans changement
        self.assertEqual(self.lib.pilotage_evaluer(p, minute(t)), 0b11)
        self.assertEqual(self.lib.pilotage_evaluer(p, minute(t) + 1), 0)
        self.msg(p, "nilm/maison/cmd/chauffe_eau", "ON", t)
        self.assertEqual(self.lib.pilotage_evaluer(p, minute(t) + 2), 0b01)
        topic, m = ctypes.create_string_buffer(64), ctypes.create_string_buffer(8)
        self.assertEqual(self.lib.pilotage_confirmation(p, CE, topic, 64, m, 8), 0)
        self.assertEqual((topic.value, m.value), (b"nilm/maison/cmd/chauffe_eau/etat", b"ON"))


if __name__ == "__main__":
    unittest.main()


def compiler_essai(sortie: Path, *options: str) -> None:
    """Compile le programme complet de la carte pour le PC (essai_appli_pc.c), avec des réglages -D… en plus."""
    fw = RACINE / "firmware"
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-DNILM_AFFICHER_DUREE=0", "-DLIAISON_ST87M01=0",
                    *options,
                    "-I", str(DOSSIER / "essai_pc"), "-I", str(DOSSIER), "-I", str(fw / "nilm_carte"),
                    "-I", str(fw / "tic"), "-I", str(fw / "mesure_vi"),
                    str(DOSSIER / "essai_appli_pc.c"), str(DOSSIER / "pilotage.c"), str(DOSSIER / "batterie_virtuelle.c"),
                    str(fw / "nilm_carte" / "appli_nilm.c"), str(fw / "nilm_carte" / "nilm_flux.c"),
                    str(fw / "nilm_carte" / "envoi_groupe.c"),
                    str(fw / "tic" / "tic_decodeur.c"), str(fw / "mesure_vi" / "mesure_vi.c"),
                    "-lm", "-o", str(sortie)], check=True)


def connexions_de(test: unittest.TestCase, sortie: str) -> list:
    """Messages publiés, connexion par connexion ; vérifie que chaque fermeture annonce le bon nombre."""
    connexions, en_cours = [], None
    for l in (l.strip() for l in sortie.splitlines()):
        if l == "CONNEXION ouverte":
            test.assertIsNone(en_cours)
            en_cours = []
        elif l.startswith("MQTT "):
            en_cours.append(l)
        elif l.startswith("CONNEXION fermee"):
            test.assertEqual(l, f"CONNEXION fermee ({len(en_cours)} messages)")
            connexions.append(en_cours)
            en_cours = None
    return connexions


BATTERIE = "MQTT nilm/maison/batterie "


@unittest.skipUnless(shutil.which("gcc"), "gcc absent")
class AppliSurPC(unittest.TestCase):
    """Programme complet de la carte (appli_nilm.c) sur PC : trames TIC du simulateur et messages MQTT simulés."""

    def test_planning_et_ordres(self):
        fw = RACINE / "firmware"
        tmp = Path(tempfile.mkdtemp())
        essai, flux = tmp / "essai", tmp / "flux.bin"
        compiler_essai(essai)
        subprocess.run([sys.executable, str(fw / "tic" / "simulateur_tic.py"), "envoyer", "--sortie", str(flux),
                        "--puissance", "800", "--debut", "2026-01-20 12:00:00", "--accel", "60", "--nb", "1800",
                        "--mqtt", "90 nilm/maison/cmd/plan 2101;R;C00003;0002AAAAA005;22;22",
                        "--mqtt", "95 nilm/maison/cmd/plan 21XX;R;C00003;0002AAAAA005;22;22",
                        "--mqtt", "1335 nilm/maison/cmd/chauffe_eau ON",
                        "--mqtt", "1400 nilm/maison/cmd/chauffe_eau ON",
                        "--mqtt", "1500 nilm/maison/cmd/chauffage OFF",
                        "--mqtt", "1510 nilm/maison/cmd/chauffe_eau/etat ON"],
                       check=True, capture_output=True)
        sortie = subprocess.run([str(essai), str(flux)], check=True, capture_output=True, text=True).stdout
        # batterie virtuelle : jauge de 5 LED, charge de 0 h à 2 h (2,5 kW), décharge à partir de 6 h (maison à 800 W)
        jauge = [l.strip() for l in sortie.splitlines() if l.startswith("JAUGE")]
        self.assertEqual(jauge, ["JAUGE 1200 50 % (3/5)", "JAUGE 0025 71 % (4/5)", "JAUGE 0050 90 % (5/5)",
                                 "JAUGE 0635 90 % (4/5)", "JAUGE 0746 70 % (3/5)", "JAUGE 0858 50 % (2/5)",
                                 "JAUGE 1009 30 % (1/5)"])
        leds = [l.strip() for l in sortie.splitlines() if l.startswith("GPIO JAUGE")]
        self.assertEqual(leds[:5], ["GPIO JAUGE%d 0" % i for i in range(1, 6)])                 # éteinte au départ
        self.assertEqual(leds[5:10], ["GPIO JAUGE1 1", "GPIO JAUGE2 1", "GPIO JAUGE3 1", "GPIO JAUGE4 0", "GPIO JAUGE5 0"])
        lignes = [l.strip() for l in sortie.splitlines() if l.startswith(("RELAIS", "BATTERIE", "RECU", "MQTT"))
                  and not l.startswith(("MQTT nilm/maison/etat", BATTERIE))]
        # envoi groupé : chaque publication dans une connexion ; mesures par 4, confirmations tout de suite,
        # niveau de la batterie en dernier (au plus un par connexion)
        connexions = connexions_de(self, sortie)
        mesures = [m for c in connexions for m in c if m.startswith("MQTT nilm/maison/etat ")]
        nilm = [l.strip() for l in sortie.splitlines() if l.startswith("NILM ")]
        self.assertEqual([m[len("MQTT nilm/maison/etat "):] for m in mesures],
                         [n[len("NILM "):] for n in nilm][:len(mesures)])      # toutes, dans l'ordre
        self.assertLess(len(nilm) - len(mesures), 4)                             # au plus 3 encore en file
        batteries = []
        for c in connexions:
            if c[-1].startswith(BATTERIE):
                batteries.append(c[-1][len(BATTERIE):])
                c = c[:-1]
            self.assertFalse(any(m.startswith(BATTERIE) for m in c))
            if all(m.startswith("MQTT nilm/maison/etat ") for m in c):
                self.assertEqual(len(c), 4)                                      # sans confirmation : une heure
                self.assertTrue(batteries)                                       # avec le niveau de la batterie
            else:
                self.assertTrue(c[-1].startswith("MQTT nilm/maison/cmd/"))       # confirmation : part tout de suite
        self.assertLess(len(connexions), len(nilm) // 4 + 8)
        # niveau de la batterie « hhmm;NN;M » : moitié pleine au départ, pleine après la charge de 0 h à 2 h,
        # jamais sous la réserve de 0,5 kWh (10 %) pendant la décharge de 6 h à 17 h
        self.assertTrue(all(re.fullmatch(r"\d{4};\d{2,3};[012]", b) for b in batteries))
        self.assertEqual(batteries[0], "1200;50;0")
        par_heure = {}                                       # le 21, jour du planning, à partir de minuit
        for b in batteries[next(i for i, b in enumerate(batteries) if b.startswith("00")):]:
            par_heure.setdefault(int(b[:2]), []).append(b)
        self.assertTrue(all(b.endswith(";1") for h in (0, 1) for b in par_heure[h]))
        self.assertTrue(all(b.endswith(";0") for h in range(2, 6) for b in par_heure[h]))
        self.assertTrue(all(b.endswith(";2") for h in range(6, 17) for b in par_heure[h]))
        self.assertTrue(all(b.endswith(";0") for b in par_heure[17]))
        self.assertIn("0151;100;1", batteries)
        self.assertEqual(min(int(b.split(";")[1]) for b in batteries), 10)
        # les deux confirmations de 12 h (même minute) partent dans une seule connexion : batterie dans chacune
        self.assertEqual(len(batteries), len(connexions))
        # les confirmations d'une minute partent ensemble, après les lignes RELAIS / BATTERIE de cette minute
        attendu = [
            "RELAIS 1200 chauffe_eau OFF (secours)", "RELAIS 1200 chauffage ON (secours)", "BATTERIE 1200 repos",
            "MQTT nilm/maison/cmd/chauffe_eau/etat OFF", "MQTT nilm/maison/cmd/chauffage/etat ON",
            "RECU nilm/maison/cmd/plan : planning ok", "RECU nilm/maison/cmd/plan : REJETE",
            "RELAIS 2200 chauffe_eau ON (secours)", "MQTT nilm/maison/cmd/chauffe_eau/etat ON",
            "BATTERIE 0000 charge",
            "RELAIS 0200 chauffe_eau OFF (plan)", "BATTERIE 0200 repos", "MQTT nilm/maison/cmd/chauffe_eau/etat OFF",
            "BATTERIE 0600 decharge",
            "RECU nilm/maison/cmd/chauffe_eau : ordre ok",
            "RELAIS 1014 chauffe_eau ON (ordre)", "MQTT nilm/maison/cmd/chauffe_eau/etat ON",
            "RECU nilm/maison/cmd/chauffe_eau : ordre deja recu",
            "RECU nilm/maison/cmd/chauffage : ordre ok",
            "RELAIS 1259 chauffage OFF (ordre)", "MQTT nilm/maison/cmd/chauffage/etat OFF",
            "RECU nilm/maison/cmd/chauffe_eau/etat : ignore", "BATTERIE 1700 repos"]
        self.assertEqual(lignes, attendu)
        self.assertGreater(sum(l.startswith("NILM ") for l in sortie.splitlines()), 100)   # le NILM tourne toujours
        # sorties relais (module Grove, actif à l'état haut par défaut) : RELAIS_BAT (D7) collé en charge seulement,
        # RELAIS_CE (D8) suit le chauffe-eau. Écrit pour un module actif à l'état bas, puis inversé.
        gpio = [l.strip() for l in sortie.splitlines() if l.startswith(("GPIO RELAIS", "RELAIS", "BATTERIE"))]
        gpio_attendu = [
            "GPIO RELAIS_BAT 1", "GPIO RELAIS_CE 1",                                   # démarrage : tout au repos
            "GPIO RELAIS_CE 1", "RELAIS 1200 chauffe_eau OFF (secours)", "RELAIS 1200 chauffage ON (secours)",
            "GPIO RELAIS_BAT 1", "BATTERIE 1200 repos",
            "GPIO RELAIS_CE 0", "RELAIS 2200 chauffe_eau ON (secours)",
            "GPIO RELAIS_BAT 0", "BATTERIE 0000 charge",
            "GPIO RELAIS_CE 1", "RELAIS 0200 chauffe_eau OFF (plan)",
            "GPIO RELAIS_BAT 1", "BATTERIE 0200 repos", "GPIO RELAIS_BAT 1", "BATTERIE 0600 decharge",
            "GPIO RELAIS_CE 0", "RELAIS 1014 chauffe_eau ON (ordre)",
            "RELAIS 1259 chauffage OFF (ordre)",
            "GPIO RELAIS_BAT 1", "BATTERIE 1700 repos"]
        inverse = {"0": "1", "1": "0"}
        gpio_attendu_haut = [l[:-1] + inverse[l[-1]] if l.startswith("GPIO") else l for l in gpio_attendu]
        self.assertEqual(gpio, gpio_attendu_haut)
        # même programme compilé pour un module actif à l'état bas (RELAIS_ACTIF_BAS=1)
        essai_bas = tmp / "essai_bas"
        compiler_essai(essai_bas, "-DRELAIS_ACTIF_BAS=1")
        sortie_bas = subprocess.run([str(essai_bas), str(flux)], check=True, capture_output=True, text=True).stdout
        gpio_bas = [l.strip() for l in sortie_bas.splitlines() if l.startswith(("GPIO RELAIS", "RELAIS", "BATTERIE"))]
        self.assertEqual(gpio_bas, gpio_attendu)

    def test_cadence_demo_quart_d_heure(self):
        """MESURES_PAR_CONNEXION=1 (démo) : une connexion par mesure NILM, avec le niveau de la batterie."""
        fw = RACINE / "firmware"
        tmp = Path(tempfile.mkdtemp())
        essai, flux = tmp / "essai_demo", tmp / "flux.bin"
        compiler_essai(essai, "-DMESURES_PAR_CONNEXION=1")
        subprocess.run([sys.executable, str(fw / "tic" / "simulateur_tic.py"), "envoyer", "--sortie", str(flux),
                        "--puissance", "800", "--debut", "2026-01-20 12:00:00", "--accel", "60", "--nb", "400"],
                       check=True, capture_output=True)
        sortie = subprocess.run([str(essai), str(flux)], check=True, capture_output=True, text=True).stdout
        nilm = [l.strip()[len("NILM "):] for l in sortie.splitlines() if l.startswith("NILM ")]
        connexions = [c for c in connexions_de(self, sortie) if not c[0].startswith("MQTT nilm/maison/cmd/")]
        self.assertGreater(len(nilm), 5)
        self.assertEqual([c[0][len("MQTT nilm/maison/etat "):] for c in connexions], nilm)   # une par mesure
        self.assertTrue(all(len(c) == 2 and c[1].startswith(BATTERIE) for c in connexions))

    def test_retard_tic_rattrape_avant_de_se_connecter(self):
        """Trames reçues par rafales de 32 ko (~100 trames, comme après une connexion du module de 100 s en
        accéléré) : la carte traite son retard avant de se connecter, et les mesures prêtes entre-temps partent
        ensemble (10 décembre : deux connexions ratées de suite avaient fait déborder le tampon de la TIC)."""
        fw = RACINE / "firmware"
        tmp = Path(tempfile.mkdtemp())
        essai, flux = tmp / "essai_rafale", tmp / "flux.bin"
        compiler_essai(essai, "-DMESURES_PAR_CONNEXION=1")
        subprocess.run([sys.executable, str(fw / "tic" / "simulateur_tic.py"), "envoyer", "--sortie", str(flux),
                        "--puissance", "800", "--debut", "2026-01-20 12:00:00", "--accel", "60", "--nb", "600"],
                       check=True, capture_output=True)
        lent = subprocess.run([str(essai), str(flux)], check=True, capture_output=True, text=True).stdout
        rafales = subprocess.run([str(essai), str(flux), "32768"], check=True, capture_output=True, text=True).stdout
        nilm = [l.strip() for l in lent.splitlines() if l.startswith("NILM ")]
        self.assertGreater(len(nilm), 15)
        self.assertEqual([l.strip() for l in rafales.splitlines() if l.startswith("NILM ")], nilm)   # rien de perdu
        mesures = [m for c in connexions_de(self, rafales) for m in c if m.startswith("MQTT nilm/maison/etat ")]
        self.assertEqual([m[len("MQTT nilm/maison/etat "):] for m in mesures], [n[len("NILM "):] for n in nilm])
        # une connexion par mesure octet par octet ; par rafales, les mesures du retard partent ensemble
        par_mesure = [c for c in connexions_de(self, lent) if c[0].startswith("MQTT nilm/maison/etat ")]
        groupees = [c for c in connexions_de(self, rafales) if c[0].startswith("MQTT nilm/maison/etat ")]
        self.assertEqual(len(par_mesure), len(nilm))
        self.assertLess(len(groupees), len(nilm) // 3)
        self.assertTrue(any(sum(m.startswith("MQTT nilm/maison/etat ") for m in c) >= 5 for c in groupees))
