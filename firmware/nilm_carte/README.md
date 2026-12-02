# NILM sur la carte (partie C)

Fait tourner le modèle NILM int8 (`nilm/notebooks/export_s7/nilm_int8.onnx`) sur la NUCLEO-N657X0-Q à partir d'une puissance mesurée en continu, et produit le message NB-IoT de 15 minutes (`docs/protocole_messages.md`).

```
simulateur TIC (journée UK-DALE, 1 minute simulée par seconde)
  -> décodeur TIC (firmware/tic) : SINSTS + horodate DATE
  -> nilm_flux : moyenne par minute, 272 dernières minutes, fenêtre prête à hh:07, :22, :37, :52
  -> modèle (code généré par ST Edge AI, Cortex-M55)
  -> nilm_flux : énergies du quart d'heure retenu -> « 1615;21;48;0;0;310 »
  -> renvoyé au PC sur le port du ST-LINK : « NILM 1615;21;48;0;0;310 »
  -> envoi groupé : mis en file, publié sur nilm/maison/etat avec les 3 suivants (une connexion par heure)
```

La mesure tension/courant (`firmware/mesure_vi`) donnera plus tard la même puissance par minute (`mes.s_minute`) : il suffira d'appeler `nilm_flux_mesure` avec elle au lieu du TIC.

| Fichier | Rôle |
|---|---|
| [`nilm_flux.h`](nilm_flux.h), [`nilm_flux.c`](nilm_flux.c) | Moyenne par minute, historique de 272 minutes, entrées (kW, sin et cos de l'heure), sortie -> Wh et message. Portable, sans HAL |
| [`attendu_nilm.py`](attendu_nilm.py) | Messages attendus sur PC pour une journée UK-DALE (même modèle, onnxruntime), et comparaison avec ce qu'a envoyé la carte |
| [`appli_nilm.h`](appli_nilm.h), [`appli_nilm.c`](appli_nilm.c) | Application complète de la carte : source de puissance au choix (`SOURCE_PUISSANCE` : TIC ou mesure V/I), étalonnage (`CAPTEURS_REELS`), NILM, lignes vers le PC par une seule fonction (`envoyer_message`), messages MQTT par l'envoi groupé |
| [`envoi_groupe.h`](envoi_groupe.h), [`envoi_groupe.c`](envoi_groupe.c) | File des messages MQTT : une connexion toutes les 4 mesures (une heure), tout de suite pour une confirmation ; messages gardés si le réseau manque. Portable, sans HAL |
| [`nilm_ia.h`](nilm_ia.h), [`nilm_ia.c`](nilm_ia.c) | Appel du modèle généré par ST Edge AI (API legacy, Cortex-M55) : conversion float <-> int8 avec l'échelle lue dans le code généré, durée du calcul |
| [`nilm_ia_npu.c`](nilm_ia_npu.c) | Même interface que `nilm_ia.c`, modèle exécuté par le NPU Neural-ART (LL_ATON) ; choix par `NILM_SUR_NPU` dans `nilm_ia.h` |
| [`npu/`](npu/) | Mise en route du NPU dans `tic_test` : RAM du NPU, horloges (y compris pendant la veille), droits d'accès RIF/RISAF ; pilote RIF compilé à part ; cache du NPU vide |
| [`remettre_ia.sh`](remettre_ia.sh) | Remet `Middlewares/ST/AI` après un « Generate Code » de CubeMX (qui efface ce dossier) |
| [`test_pc.c`](test_pc.c) | Accès au code C depuis Python pour les tests (`nilm_flux`, `envoi_groupe`) |
| [`validation_carte.md`](validation_carte.md) | Résultats sur la carte : journée UK-DALE complète, comparaison avec le PC |
| [`../nilm_npu/`](../nilm_npu/) | Même chaîne avec le modèle sur le NPU Neural-ART |

Réglages (identiques à `nilm_meta.json`) : fenêtre de 272 minutes, une fenêtre toutes les 15 minutes, minutes 130 à 144 retenues. Les fenêtres finissent à hh:07, :22, :37 et :52 pour que le quart d'heure retenu commence pile à hh:00, :15, :30 ou :45 (retard de 2 h 07 à 2 h 22). Une minute sans mesure est mise à 0 sur les 3 entrées, comme à l'entraînement.

Test : `python -m unittest tests.test_nilm_flux_c` (le code C donne les mêmes messages que la fenêtre glissante du notebook semaine07, à 1 Wh près, y compris avec plusieurs mesures par minute et un trou de 12 minutes).

## Envoi groupé

Ouvrir une connexion NB-IoT (TLS et MQTT) coûte bien plus de données que les messages eux-mêmes. Le [budget de données](../../docs/budget_donnees_sim.md) a retenu **une connexion par heure qui envoie les 4 mesures ensemble** (22 % du forfait avec la reprise de session TLS). `envoi_groupe` le fait :

- `envoi_mesure()` : le message de 15 minutes (`nilm/maison/etat`) est mis en file ; quand 4 mesures attendent, la carte se connecte et les envoie, dans l'ordre, un PUBLISH par message. `envoi_cadence()` change ce nombre : `MESURES_PAR_CONNEXION 1` dans `appli_nilm.h` donne une connexion toutes les 15 minutes, pour la démo et la journée de mesure (un ordre de Home Assistant arrive alors en 15 minutes au plus au lieu d'une heure) ;
- `envoi_etat()` : le niveau de la batterie (`nilm/maison/batterie`, `hhmm;NN;M`, voir [`protocole_messages.md`](../../docs/protocole_messages.md)) est gardé à part, remplacé chaque minute par le plus récent, et publié en dernier dans chaque connexion. Il n'ouvre jamais de connexion à lui seul. S'il n'a pas pu partir, il est gardé pour la connexion suivante ;
- `envoi_urgent()` : une confirmation de relais (`nilm/maison/cmd/<appareil>/etat`, plus tard une alerte) part tout de suite ; la connexion emporte aussi les mesures en attente. Un message reçu et confirmé pendant une connexion part dans la même connexion ;
- si le réseau manque (ouverture ou publication ratée), les messages non publiés restent en file, et la carte réessaie au message suivant (au plus tard 15 minutes après) ;
- la file garde 16 messages (4 h de mesures) : au-delà, le plus ancien est jeté et compté (`envoi.perdus`) ;
- un topic de plus de 48 caractères ou un message de plus de 50 (limite du ST87M01) est refusé (`envoi.refuses`).

L'envoi passe par trois fonctions de `appli_nilm.c`, `liaison_ouvrir()`, `liaison_publier(topic, message)` et `liaison_fermer(n)`, qui renvoient 0 si tout va bien. Aujourd'hui elles écrivent vers le PC :

```
NILM 1500;0;0;0;0;200
CONNEXION ouverte
MQTT nilm/maison/etat 1415;0;0;0;0;200
MQTT nilm/maison/etat 1430;0;0;0;0;200
MQTT nilm/maison/etat 1445;0;0;0;0;200
MQTT nilm/maison/etat 1500;0;0;0;0;200
MQTT nilm/maison/batterie 1721;10;0
CONNEXION fermee (5 messages)
```

Le pilote du ST87M01 (partie B) n'aura qu'à les remplacer : connexion au broker, `AT#MQTTPUB`, déconnexion. Dans le projet CubeIDE `tic_test`, copier `envoi_groupe.c` et `envoi_groupe.h` à côté de `appli_nilm.c`.

Test : `python -m unittest tests.test_envoi_groupe_c` (4 mesures, 3 mesures, message urgent, réseau absent puis revenu, publication ratée au milieu, file pleine, messages trop longs, confirmation pendant une connexion, cadence d'un quart d'heure, niveau de la batterie en fin de connexion). Le programme complet compilé sur PC est vérifié par `tests.test_pilotage_c` (dont le niveau de la batterie heure par heure et la cadence de démo).

## Générer le modèle pour le Cortex-M55

Sans l'option `--st-neural-art`, ST Edge AI génère du code pour le processeur seul (quelques dizaines de ms par calcul, pour un calcul toutes les 15 minutes). Le NPU viendra ensuite.

```bash
XC=~/STM32Cube/Repository/Packs/STMicroelectronics/X-CUBE-AI/10.2.0
$XC/Utilities/macarm/stedgeai generate --target stm32n6 --c-api legacy \
    -m ~/Desktop/MASTER/Projet/Modele_IA/export_s7/nilm_int8.onnx --name network \
    --inputs-ch-position chfirst --outputs-ch-position chfirst \
    -o ~/Desktop/MASTER/Projet/04_Carte_mesure_TIC/nilm_ia
```

Résultat (ST Edge AI Core 2.2) : 6,2 M MACC, poids 76 Ko, activations 59 Ko, **entrée et sortie en int8** (entrée : échelle 0,0252, zéro -88 ; sortie : échelle 0,1626, zéro 37). Intégration dans le projet CubeIDE : fichiers `network*.c/h` dans `FSBL/Core`, en-têtes `Middlewares/ST/AI/Inc` et bibliothèque `NetworkRuntime1020_CM55_GCC` ajoutés dans les réglages du projet, pile portée à 16 Ko.

## Essai avec le simulateur

```bash
python simulateur_tic.py envoyer --port /dev/tty.usbmodem102 --ukdale ~/Desktop/MASTER/Projet/Modele_IA/house_1/an1 \
    --jour 2014-01-15 --accel 60 --retour --journal carte.txt
python attendu_nilm.py --ukdale ~/Desktop/MASTER/Projet/Modele_IA/house_1/an1 --jour 2014-01-15 --journal carte.txt
```

Avec `--accel 60`, le simulateur envoie la moyenne de chaque minute UK-DALE (une trame par minute simulée) ; le premier message arrive après 272 trames (environ 4 min 30), puis un toutes les 15 secondes. Choisir un jour de la période de test du modèle (après fin novembre 2013).

## Programme complet de la carte (projet CubeIDE `tic_test`)

`main.c` ne garde que l'initialisation générée par CubeMX et trois appels : `appli_init()` (après le port COM1), `appli_pas()` dans `while (1)`, et `appli_echantillon(tension, courant)` dans l'interruption de l'ADC. Réglages dans `appli_nilm.h` :

| Réglage | Valeur | Effet |
|---|---|---|
| `SOURCE_PUISSANCE` | `SOURCE_TIC` (défaut) | NILM alimenté par les trames TIC (simulateur ou Linky) |
| | `SOURCE_VI` | NILM alimenté par la mesure de la carte ; une ligne `VI hhmm U=… I=… P=… S=… fp=…` par minute ; une trame TIC éventuelle remet l'horloge à l'heure |
| `CAPTEURS_REELS` | 0 (défaut) / 1 | Volts sur le connecteur (GBF) / coefficients de la pince SCT-013 (22 Ω) et de l'adaptateur 230 V → 9 V (pont 100 kΩ / 8,2 kΩ) |
| `MESURES_PAR_CONNEXION` | 4 (défaut) / 1 | Une connexion NB-IoT par heure, au quotidien (22 % du forfait) / une toutes les 15 minutes, pour la démo et la journée de mesure |
| `DEPART_HORODATE` | `"H261105000000"` | Heure de départ en mode V/I tant que l'heure n'est pas connue |

### NILM sur le NPU dans le programme complet (`NILM_SUR_NPU 1`)

Pas de mémoire externe : le modèle est généré avec le profil `nilm-interne` ([`../nilm_npu/interne`](../nilm_npu/interne)), poids et calculs dans l'AXISRAM3. Dans le projet `tic_test` :

1. `FSBL/Core/Src/npu/` : copier depuis le pack X-CUBE-AI 10.2.0 (`Middlewares/ST/AI/Npu/ll_aton`) les `.h` et `ll_aton.c`, `ll_aton_cipher.c`, `ll_aton_dbgtrc.c`, `ll_aton_debug.c`, `ll_aton_lib.c`, `ll_aton_lib_sw_operators.c`, `ll_aton_rt_main.c`, `ll_aton_runtime.c`, `ll_aton_util.c`, `ll_sw_float.c`, `ll_sw_integer.c`, `ecloader.c` ; depuis `Npu/Devices/STM32N6XX` : `ATON.h`, `mcu_cache.c/h`, `npu_cache.h` ; plus les fichiers de [`npu/`](npu/) de ce dossier.
2. Dans la copie de `ll_aton_config.h`, juste avant `/* Check definition of LL_ATON_PLATFORM */`, ajouter les réglages (évite de toucher aux réglages du projet CubeIDE) :
   ```c
   #ifndef LL_ATON_PLATFORM
   #define LL_ATON_PLATFORM LL_ATON_PLAT_STM32N6
   #endif
   #ifndef LL_ATON_OSAL
   #define LL_ATON_OSAL LL_ATON_OSAL_BARE_METAL
   #endif
   #ifndef LL_ATON_RT_MODE
   #define LL_ATON_RT_MODE LL_ATON_RT_ASYNC
   #endif
   #ifndef LL_ATON_SW_FALLBACK
   #define LL_ATON_SW_FALLBACK 1          /* 16 étapes du modèle en logiciel (Pad, SpaceToDepth...) */
   #endif
   #ifndef LL_ATON_DBG_BUFFER_INFO_EXCLUDED
   #define LL_ATON_DBG_BUFFER_INFO_EXCLUDED 1
   #endif
   ```
3. Code du modèle : `nilm_npu/interne/generer.sh`, puis `sortie/network.c` copié en `npu/network_npu.c`, et `python raw_vers_c.py sortie/network_atonbuf.AXISRAM3.raw npu/nilm_npu_poids.c`.
4. `nilm_ia_npu.c` dans `FSBL/Core/Src` (à côté de `nilm_ia.c`). Le dossier `Core/Src` étant déjà compilé par CubeIDE, `npu/` l'est aussi : rien à changer dans le projet.

Au démarrage, la carte envoie `DEMARRAGE : modele etat 0` (0 = prêt) ; chaque ligne NILM se termine par `t=<durée>us` tant que `NILM_AFFICHER_DUREE` vaut 1. Si le NPU ne répond plus pendant une seconde, la carte envoie `NILM ERREUR calcul=-10` et le NPU est abandonné.

Taille du programme avec le NPU : environ 175 Ko de code et données constantes sur les 255 Ko de l'AXISRAM2 réservés au FSBL (le modèle pour le processeur n'est plus lié quand `NILM_SUR_NPU` vaut 1).
