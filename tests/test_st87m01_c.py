"""Compile le pilote du ST87M01 de la carte (firmware/nilm_carte/st87m01.c) et le fait dialoguer avec le
faux module (firmware/tests_st87m01/faux_st87m01.py), qui reproduit les comportements vus sur le kit :
cycle en TLS, abonnements exacts, commandes retenues, joker non affiché, pile bloquée, accès Internet
perdu, APN effacé. Le pilote est branché sur l'envoi groupé de la carte (envoi_groupe.c), comme sur la carte."""
import ctypes
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

RACINE = Path(__file__).resolve().parents[1]
CARTE = RACINE / "firmware" / "nilm_carte"
sys.path.insert(0, str(RACINE / "firmware" / "tests_st87m01"))

from faux_st87m01 import FauxST87M01, HorlogeSimulee  # noqa: E402

ECRIRE = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_char_p)
LIRE = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32)
MAINTENANT = ctypes.CFUNCTYPE(ctypes.c_uint32)
ATTENDRE = ctypes.CFUNCTYPE(None, ctypes.c_uint32)
RECU = ctypes.CFUNCTYPE(None, ctypes.c_char_p, ctypes.c_char_p)
JOURNAL = ctypes.CFUNCTYPE(None, ctypes.c_char_p)
OUVRIR = ctypes.CFUNCTYPE(ctypes.c_int)
PUBLIER = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_char_p, ctypes.c_char_p)
FERMER = ctypes.CFUNCTYPE(None, ctypes.c_uint16)


class Es(ctypes.Structure):
    _fields_ = [("ecrire", ECRIRE), ("lire_ligne", LIRE), ("maintenant_ms", MAINTENANT),
                ("attendre_ms", ATTENDRE), ("message_recu", RECU), ("journal", JOURNAL)]


class Config(ctypes.Structure):
    _fields_ = [("broker", ctypes.c_char_p), ("port", ctypes.c_uint16), ("tls", ctypes.c_uint8),
                ("profil_tls", ctypes.c_uint8), ("client", ctypes.c_char_p), ("utilisateur", ctypes.c_char_p),
                ("mdp", ctypes.c_char_p), ("apn", ctypes.c_char_p), ("abonnements", ctypes.c_char_p * 4),
                ("keepalive_s", ctypes.c_uint16), ("attente_commandes_ms", ctypes.c_uint32),
                ("attente_attache_ms", ctypes.c_uint32), ("attente_reseau_ms", ctypes.c_uint32),
                ("attente_reset_ms", ctypes.c_uint32), ("relances_reseau", ctypes.c_uint8),
                ("reprises", ctypes.c_uint8), ("attente_ping_s", ctypes.c_uint8)]


class Compteurs(ctypes.Structure):
    _fields_ = [(n, ctypes.c_uint16) for n in
                ("connexions", "echecs", "reprises", "relances_radio", "remises_a_zero", "recus_total", "recus_perdus")]


class Liaison(ctypes.Structure):
    _fields_ = [("ouvrir", OUVRIR), ("publier", PUBLIER), ("fermer", FERMER)]


def setUpModule():
    global lib, dossier
    if not shutil.which("cc"):
        raise unittest.SkipTest("compilateur C absent")
    dossier = tempfile.mkdtemp()
    so = Path(dossier) / "libst87.so"
    subprocess.run(["cc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-o", str(so),
                    str(CARTE / "st87m01.c"), str(CARTE / "envoi_groupe.c"), f"-I{CARTE}"], check=True)
    lib = ctypes.CDLL(str(so))
    lib.st87_taille.restype = ctypes.c_size_t
    lib.st87_compteurs.restype = ctypes.POINTER(Compteurs)
    lib.envoi_mesure.argtypes = lib.envoi_urgent.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]
    lib.envoi_etat.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]


def tearDownModule():
    shutil.rmtree(dossier, ignore_errors=True)


class Banc:
    """Le pilote en C, le faux module en Python, une horloge simulée ; l'envoi groupé de la carte au-dessus."""

    def __init__(self, attache=True, confirmer=True, **faux):
        self.h = HorlogeSimulee()
        self.module = FauxST87M01(horloge=self.h, **faux)
        if attache:  # module déjà attaché, comme entre deux cycles
            self.h.avancer(self.module.attache_apres)
            self.module.ipcfg_attendu = False
            self.module.sortie.clear()
        self.recus, self.trace = [], []
        self.confirmer = confirmer
        self._cb = [ECRIRE(self.ecrire), LIRE(self.lire), MAINTENANT(lambda: int(self.h.maintenant() * 1000)),
                    ATTENDRE(lambda ms: self.h.avancer(ms / 1000)), RECU(self.recu), JOURNAL(self.journal)]
        es = Es(*self._cb)
        self.cfg = Config()
        lib.st87_config_defaut(ctypes.byref(self.cfg))
        self._chaines = [b"10.0.0.1", b"module_nbiot", b"secret"]
        self.cfg.broker, self.cfg.utilisateur, self.cfg.mdp = self._chaines
        self.m = ctypes.create_string_buffer(lib.st87_taille())
        lib.st87_init(self.m, ctypes.byref(es), ctypes.byref(self.cfg))
        # envoi groupé de la carte, branché sur le pilote comme dans appli_nilm.c
        self.envoi = ctypes.create_string_buffer(4096)
        self.liaison = Liaison(OUVRIR(lib.st87_ouvrir), PUBLIER(lib.st87_publier), FERMER(lib.st87_fermer))
        lib.envoi_init(self.envoi, ctypes.byref(self.liaison))

    def reconfigurer(self, **champs):
        for k, v in champs.items():
            setattr(self.cfg, k, v)
        es = Es(*self._cb)
        lib.st87_init(self.m, ctypes.byref(es), ctypes.byref(self.cfg))

    # -- entrées-sorties du pilote
    def ecrire(self, texte):
        self.module.ecrire(texte.decode())
        return 0

    def lire(self, tampon, taille, delai_ms):
        l = self.module.lire_ligne(delai_ms / 1000)
        if l is None:
            return 0
        b = l.encode()[: taille - 1] + b"\0"
        ctypes.memmove(tampon, b, len(b))
        return 1

    def recu(self, topic, message):
        t, m = topic.decode(), message.decode()
        self.recus.append((t, m))
        if self.confirmer and t.endswith(("chauffe_eau", "chauffage")):   # comme pilotage.c : le relais bascule
            lib.envoi_urgent(self.envoi, f"{t}/etat".encode(), m.encode())

    def journal(self, texte):
        self.trace.append(texte.decode())

    # -- raccourcis
    def cpt(self):
        return lib.st87_compteurs(self.m).contents

    def mesure(self, message=b"1615;21;48;0;0;310"):
        return lib.envoi_mesure(self.envoi, b"nilm/maison/etat", message)

    def cycle(self):
        """une connexion avec une mesure (cadence de démo)"""
        lib.envoi_cadence(self.envoi, 1)
        self.mesure()


class TestCycle(unittest.TestCase):
    def test_cycle_tls_nominal(self):
        b = Banc()
        b.cycle()
        cmds = b.module.recues
        self.assertIn("AT#SOCKETCREATE=5,0,TCP,,60,60,0,2,1", cmds)
        self.assertTrue(any(c.startswith("AT#MQTTCONNECT=5,0,10.0.0.1,8884,module_nbiot,") for c in cmds))
        self.assertIn("AT#MQTTCFG=nilm_01,60,60,3,120", cmds)
        self.assertIn("AT#MQTTSUB=nilm/maison/cmd/plan,1,nilm/maison/cmd/chauffe_eau,1,nilm/maison/cmd/chauffage,1",
                      cmds)
        self.assertFalse(any("+" in t for t in b.module.abonnements))       # pas de joker
        # mesure entière (entre guillemets), puis confirmation du relais dans la MÊME connexion
        self.assertEqual(b.module.publies, [("nilm/maison/etat", "1615;21;48;0;0;310"),
                                            ("nilm/maison/cmd/chauffe_eau/etat", "OFF")])
        self.assertEqual(cmds.count("AT#MQTTCONNECT=5,0,10.0.0.1,8884,module_nbiot,secret"), 1)
        self.assertEqual(cmds[-1], "AT#MQTTDISC")                         # pas de AT#SOCKETCLOSE ensuite
        self.assertIn(("nilm/maison/cmd/plan", b.module.plan), b.recus)
        self.assertNotIn("AT+CFUN=1", cmds)                                # déjà attaché : pas de relance
        self.assertNotIn("AT#IPPING", " ".join(cmds))                      # pas de ping sans échec
        self.assertEqual(b.cpt().connexions, 1)

    def test_mot_de_passe_absent_du_journal(self):
        b = Banc()
        b.cycle()
        self.assertTrue(any("AT#MQTTCONNECT=..." in l for l in b.trace))
        self.assertFalse(any("secret" in l for l in b.trace))

    def test_connexion_par_heure(self):
        b = Banc()
        for _ in range(3):
            b.mesure()
        self.assertEqual(b.module.publies, [])                            # 3 mesures : pas encore de connexion
        b.mesure()
        self.assertEqual([p[0] for p in b.module.publies].count("nilm/maison/etat"), 4)
        self.assertEqual(b.cpt().connexions, 1)

    def test_clair_1883(self):
        b = Banc()
        b.reconfigurer(tls=0, port=1883)
        b.cycle()
        self.assertIn("AT#SOCKETCREATE=5,0,TCP,,60,60", b.module.recues)
        self.assertTrue(any(",1883," in c for c in b.module.recues))

    def test_demarrage_sans_attache(self):
        b = Banc(attache=False)
        b.cycle()
        self.assertIn("AT+CFUN=1", b.module.recues)
        self.assertEqual(len([p for p in b.module.publies if p[0] == "nilm/maison/etat"]), 1)

    def test_apn_efface_reecrit(self):
        b = Banc(apn="")
        b.cycle()
        self.assertIn('AT+CGDCONT=5,"IP","eapn1.net"', b.module.recues)
        self.assertEqual(b.module.apn, "eapn1.net")
        self.assertTrue(b.module.publies)

    def test_message_avec_guillemet_refuse(self):
        b = Banc(retenus={})        # appel direct, sans l'envoi groupé : pas de commande à confirmer
        self.assertEqual(lib.st87_ouvrir(), 0)
        self.assertEqual(lib.st87_publier(b"nilm/maison/etat", b'a"b'), -3)
        lib.st87_fermer(0)

    def test_sans_commande_retenue(self):
        b = Banc(retenus={})
        b.cycle()
        self.assertEqual(b.recus, [])
        self.assertEqual(len(b.module.publies), 1)


class TestReprise(unittest.TestCase):
    def test_reseau_coupe_retabli_par_cfun(self):
        b = Banc(coupure_a=1)       # 27 nov : 2152, ping sans réponse, CFUN rétablit
        b.cycle()
        c = b.cpt()
        self.assertEqual((c.connexions, c.reprises, c.remises_a_zero), (1, 1, 0))
        self.assertIn("AT#IPPING=5,8.8.8.8,120,10,1", b.module.recues)
        self.assertNotIn("AT#RESET=1", b.module.recues)
        self.assertTrue(b.module.publies)

    def test_reseau_deux_relances(self):
        b = Banc(coupure_a=1, coupures=2)
        b.cycle()
        self.assertEqual(b.module.recues.count("AT+CFUN=1"), 2)
        self.assertTrue(b.module.publies)

    def test_pile_bloquee_remise_a_zero(self):
        b = Banc(bloque_apres=1)
        b.cycle()                    # 1re connexion : mesure publiée, puis la pile se bloque à la confirmation
        n = len(b.module.recues)
        b.cycle()                    # 2e : AT#RESET=1 tout de suite (10 déc), sans connexion vouée au 2220
        suite = b.module.recues[n:]
        self.assertEqual(suite[0], "AT#RESET=1")
        self.assertNotIn("AT#RESET=0", b.module.recues)
        self.assertEqual(b.cpt().remises_a_zero, 1)
        self.assertEqual(sum(c.startswith("AT#MQTTCONNECT=") for c in suite), 1)
        etats = [p for p in b.module.publies if p[0] == "nilm/maison/etat"]
        self.assertEqual(len(etats), 2)
        # la confirmation ratée de la 1re connexion n'est pas perdue : envoi_groupe la garde en file
        self.assertIn(("nilm/maison/cmd/chauffe_eau/etat", "OFF"), b.module.publies)

    def test_broker_injoignable_abandon_sans_remise_a_zero(self):
        b = Banc(broker_injoignable=1)   # 10 déc : 2152 mais le ping passe ; AT#RESET=1 n'y changeait rien
        b.cycle()
        c = b.cpt()
        self.assertEqual((c.connexions, c.echecs, c.remises_a_zero), (0, 1, 0))
        self.assertNotIn("AT#RESET=1", b.module.recues)
        self.assertNotIn("AT+CFUN=0", b.module.recues)
        self.assertEqual(b.module.publies, [])
        b.mesure()                       # le broker revient : la mesure gardée part avec la nouvelle
        self.assertEqual(len([p for p in b.module.publies if p[0] == "nilm/maison/etat"]), 2)
        self.assertNotIn("AT#RESET=1", b.module.recues)

    def test_broker_injoignable_deux_fois_remise_a_zero(self):
        b = Banc(broker_injoignable=3)
        b.cycle()                        # 1re ouverture : abandon sans remise à zéro
        b.mesure()                       # 2e : encore 2152 -> AT#RESET=1 -> encore 2152 -> abandon
        self.assertEqual(b.module.recues.count("AT#RESET=1"), 1)
        self.assertEqual(b.cpt().connexions, 0)
        b.mesure()                       # 3e : le broker répond
        self.assertEqual(b.module.recues.count("AT#RESET=1"), 1)
        self.assertEqual(len([p for p in b.module.publies if p[0] == "nilm/maison/etat"]), 3)

    def test_reseau_jamais_retabli(self):
        b = Banc(coupure_a=1, coupures=99)
        b.cycle()
        c = b.cpt()
        self.assertEqual(c.connexions, 0)
        self.assertEqual(c.echecs, 1)
        self.assertEqual(b.module.publies, [])
        b.module.coupures, b.module.internet = 0, True   # le réseau revient : la mesure gardée part au cycle suivant
        b.mesure()
        self.assertEqual(len([p for p in b.module.publies if p[0] == "nilm/maison/etat"]), 2)


class TestReception(unittest.TestCase):
    def test_commandes_transmises_en_connexion(self):
        b = Banc(retenus={"nilm/maison/cmd/chauffe_eau": "ON", "nilm/maison/cmd/chauffage": "OFF"})
        b.cycle()
        self.assertEqual(sorted(b.recus), [("nilm/maison/cmd/chauffage", "OFF"), ("nilm/maison/cmd/chauffe_eau", "ON")])
        self.assertEqual(b.cpt().connexions, 1)   # les deux confirmations dans la même connexion
        self.assertIn(("nilm/maison/cmd/chauffe_eau/etat", "ON"), b.module.publies)
        self.assertIn(("nilm/maison/cmd/chauffage/etat", "OFF"), b.module.publies)

    def test_joker_jamais_utilise(self):
        b = Banc()
        b.reconfigurer(abonnements=(ctypes.c_char_p * 4)(b"nilm/maison/cmd/plan", None, None, None))
        b.cycle()
        self.assertEqual(b.recus, [("nilm/maison/cmd/plan", b.module.plan)])


if __name__ == "__main__":
    unittest.main()
