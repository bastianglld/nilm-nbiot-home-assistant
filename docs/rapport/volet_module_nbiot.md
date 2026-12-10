# Volet module NB-IoT : faire voyager les messages entre la maison et le serveur

Partie B du projet (Merveil Joresse N'Goulou Wamena), 10 décembre 2026.

## En bref

Le boîtier n'a ni Wi-Fi ni câble réseau : il parle au serveur par le réseau mobile NB-IoT, grâce au module ST87M01 de STMicroelectronics. Ce module a été proposé par ST. La partie B l'a étudié, a obtenu l'accès Internet de la carte SIM, puis a établi et testé sur le kit d'évaluation la façon de se connecter au serveur, d'envoyer les mesures et de recevoir les ordres.

- **Ce qui marche** : le module se connecte au broker MQTT du serveur en chiffré (TLS), envoie les mesures, reçoit le planning de l'EMS et les ordres de Home Assistant, puis confirme l'état des relais. Dernier essai le 9 décembre 2026 : 4 cycles chiffrés sur 4, de 15 à 20 secondes chacun (84 s une fois, à cause d'un changement de cellule pendant la connexion).
- **Comment** : le module ne reste pas connecté. Il se réveille, échange, se déconnecte et se rendort. Une connexion par heure au quotidien, toutes les 15 minutes pendant la démonstration.
- **Combien** : environ 4,9 ko de données par connexion chiffrée, mesurés sur le portail de l'opérateur. Une connexion par heure utilise environ 18 % du forfait de 50 Mo d'ici mi-février.
- **Depuis la carte** : le 10 décembre, la carte NUCLEO a fait son premier cycle chiffré complet avec le pilote du module, en 17 secondes ; son message est arrivé dans Home Assistant.
- **Reste à faire** : envoyer les vraies mesures du NILM et la confirmation des relais depuis la carte.

## Pourquoi le NB-IoT

**La demande.** Le sujet de STMicroelectronics impose une remontée des données par le réseau NB-IoT et propose pour cela le module ST87M01. À la demande d'Éric Djakam, nous avons comparé le NB-IoT aux protocoles déjà présents dans les maisons, en les rangeant par étage du modèle OSI.

| Étage | Protocole | Pour notre boîtier |
| --- | --- | --- |
| Support (radio, câble) | NB-IoT | retenu : seul à sortir de la maison sans box |
| Support | Wi-Fi, Thread | dépendent de la box ou d'un routeur de la maison |
| Application | MQTT | retenu : intégré au module et compris par Home Assistant |
| Application | CoAP, LwM2M | plus légers, sur UDP : piste pour une version optimisée |
| Application | Matter, EEBus | restent dans la maison, avec un contrôleur local |
| Application | Modbus | lecture des registres d'un appareil (RS-485 ou TCP) : option pour un vrai onduleur |

**Du compteur au boîtier.** Pour connaître la consommation et le tarif en cours, le boîtier lit le compteur Linky par sa sortie TIC : un câble, une trame par seconde avec la puissance, les index, le tarif et la couleur Tempo. Chain 2 joue le même rôle en Italie. Meters and More, lui, relie le compteur au distributeur et n'est pas accessible depuis la maison.

**Ce qu'il faut retenir.** Le NB-IoT n'est pas un concurrent de Matter ou d'EEBus : c'est un transport, sur lequel circule ici MQTT. Il fonctionne même si l'Internet de la maison est coupé et consomme très peu, mais il ne parle pas aux appareils de la maison : pour eux, le boîtier utilise la TIC du compteur et des relais câblés. Décision consignée dans l'[ADR 0002](../adr/0002-nbiot-liaison-boitier-serveur.md).

**Le débit n'est pas le problème.** Le NILM tourne sur la carte : seuls les résultats voyagent. Une mesure fait 18 caractères ; quatre mesures et le planning passent en une seconde au plus bas débit du module. Ce qui limite, c'est le forfait de la SIM et la taille des messages (50 caractères au plus pour le module).

## Comment ça marche

![La liaison de la partie B, de la carte au broker ; en bleu, ce que la partie B a réglé](../figures/chaine_module_nbiot.png)

La carte NUCLEO pilote le module par une liaison série, avec des commandes texte (« commandes AT »). Le module passe par l'antenne de l'opérateur, puis par Internet jusqu'au broker MQTT, sur le serveur Azure de Mathieu. Le broker transmet les mesures à Home Assistant et à l'EMS ; il garde le planning et les ordres en mémoire (*retain*) jusqu'à la prochaine connexion du boîtier.

**Un cycle**, tel qu'il a été validé :

1. connexion chiffrée au broker ;
2. envoi des mesures ;
3. abonnement aux sujets du planning et des ordres : le broker livre aussitôt ceux qu'il gardait ;
4. confirmation de l'état réel des relais à Home Assistant ;
5. déconnexion, puis veille du module jusqu'au cycle suivant.

Entre deux cycles, le module reste inscrit sur le réseau et garde son adresse : il n'a pas besoin de refaire sa mise en route radio (39 s), seulement au démarrage ou après une erreur.

## Ce qui a été réglé sur le kit

Les essais ont été menés sur le kit d'évaluation EVKITST87M01-2, d'abord à la main dans la console de ST, puis avec un script Python (`cycle_st87m01.py`) qui pilote le module comme le fera la carte. Chaque obstacle et sa solution sont détaillés dans le journal des tests ; voici les principaux.

| Obstacle | Cause | Solution |
| --- | --- | --- |
| Le réseau refuse le module (5 et 6 novembre) | la SIM n'était pas encore activée par l'opérateur (Wireless Logic) | SIM enregistrée et activée le 6 novembre ; le module s'attache aussitôt |
| Attaché au réseau, mais rien ne sort vers Internet (6 au 18 novembre) | la SIM doit s'identifier auprès du réseau privé de l'opérateur, avec des identifiants fournis dans le fichier d'activation et qui n'avaient pas été repérés | identifiants saisis et sauvegardés dans le module ; confirmé avec ST lors d'un appel le 19 novembre |
| Premier ping parfois sans réponse | cause probable, non prouvée : le premier paquet après un repos peut mettre plus de 20 s | délai porté à 120 s : toutes les séries réussissent |
| Réglage du réseau perdu (25 novembre) | redémarrage du module sans sauvegarde | vérifier ce réglage à chaque démarrage, et toujours redémarrer avec sauvegarde |
| Mesure coupée à 4 caractères | le « ; » du message sépare deux commandes AT | message placé entre guillemets |
| Ordres reçus mais jamais affichés | avec un abonnement générique (`nilm/maison/cmd/+`), le module accuse réception sans montrer le message ; ce n'est pas documenté par ST | abonnement à chaque sujet par son nom exact |
| Ordre livré avec plusieurs minutes de retard | en veille profonde (PSM), le module n'est plus joignable jusqu'à sa prochaine émission | fonctionnement par cycles : l'ordre attend au broker et part au cycle suivant |
| Connexion permanente impossible | le module n'envoie pas son message de maintien (keep-alive) ; le broker coupe, et la pile MQTT du module reste bloquée | connexion permanente écartée ; redémarrage du module si la pile se bloque |
| Certificat du broker refusé (27 novembre) | le module se connecte par adresse IP, alors que le certificat Let's Encrypt porte le nom du serveur | Mathieu a créé une petite autorité pour l'équipe et un certificat qui contient l'adresse IP, sur un port réservé au module (8884) |
| Mot de passe refusé (9 décembre) | réglage du broker après le changement de mot de passe | diagnostiqué en envoyant la connexion à la main dans la console de ST, corrigé par Mathieu |

**Mesures de couverture.** Le signal reçu va de −44 à −91 dBm selon les salles, pour une sensibilité du module d'environ −116 dBm : la marge est confortable partout. Il restera à mesurer au tableau électrique d'une vraie maison.

## Sécurité

- **Chiffrement** : le port non chiffré (1883), ouvert pour les essais, a été fermé par Mathieu le 2 décembre, en même temps que le changement du mot de passe du module. Le module ne peut donc plus passer que par le port chiffré 8884, validé le 9 décembre.
- **Vérification du serveur** : le module vérifie le certificat du broker avec le certificat racine de l'équipe, chargé dans son stockage sécurisé. Un script (`certificat_at.py`) convertit le certificat en commande AT et refuse les certificats RSA, que le module ne sait pas vérifier.
- **Secrets** : les identifiants de la SIM, du réseau et du broker ne figurent ni dans le dépôt ni dans ce rapport. Sur la carte, ils sont dans un fichier local exclu du dépôt (`identifiants_broker.h`), et le pilote ne recopie jamais le mot de passe dans son journal.
- **Reste à faire** : un compte par boîtier, avec des droits limités à ses propres sujets (avec Mathieu).

## Combien de données, et à quelle fréquence

Le forfait de la SIM du kit est de 50 Mo sur 6 mois. Avant les essais, nous avions estimé le coût de chaque stratégie avec un script (`budget_donnees.py`). Le 2 décembre, le portail de l'opérateur a donné les vrais chiffres, en regroupant les cycles des 26 et 27 novembre par session :

| Cycle | Volume mesuré |
| --- | --- |
| en clair (essais) | environ 1,85 ko |
| chiffré (TLS) | environ 4,9 ko |

La différence vient de la poignée de main TLS, refaite à chaque connexion. L'estimation de départ (2,7 ko par connexion TLS) était trop optimiste ; la mesure (4,9 ko) a confirmé le choix d'une connexion par heure. Ce coût dépend donc du nombre de connexions, pas du nombre de mesures. Projection en TLS jusqu'à mi-février :

| Fréquence | Part du forfait |
| --- | --- |
| une connexion toutes les 15 minutes | environ 71 % |
| une connexion par heure, avec 4 mesures | environ 18 % |

**Décision de l'équipe (2 décembre)** : une connexion par heure au quotidien, toutes les 15 minutes pour la démonstration et la journée de mesure. Un ordre donné depuis Home Assistant arrive donc en une heure au plus au quotidien, en 15 minutes pendant la démonstration.

**Énergie (estimation, non mesurée).** D'après les durées mesurées et les courants du Design Guide de ST, presque toute l'énergie du module part dans les quelques secondes d'échange : la veille est négligeable. Un cycle toutes les 15 minutes représenterait au plus environ 0,7 Wh par jour pour le module seul. Le boîtier, installé au tableau électrique, peut être alimenté par le secteur.

## Le pilote du module sur la carte

Le 9 décembre, la procédure validée sur le kit a été écrite en C, dans un pilote indépendant du matériel (`firmware/nilm_carte/st87m01.c`). Il se branche sur l'envoi groupé de Bastian à la place de ses fonctions de liaison : ouvrir la connexion, publier, fermer.

- **Ce qu'il fait** : vérification du réglage réseau au démarrage, connexion chiffrée, envoi des mesures, abonnement aux sujets exacts, transmission des ordres reçus à l'application de la carte, déconnexion.
- **Quand ça se passe mal** : il essaie d'abord un ping ; sans réponse, il relance la radio ; en dernier recours, il redémarre le module (avec sauvegarde). Les délais tiennent compte des cas observés, comme les 58 s d'une connexion pendant un changement de cellule.
- **Testé sur PC** : 14 cas, avec un faux module qui reproduit les réponses et les pannes vues sur le kit (coupure du réseau, pile MQTT bloquée, réglage perdu, message refusé).
- **Branchement** : le kit du module reste à côté de la carte, relié par trois fils (réception, émission, masse) sur l'USART3 de la NUCLEO (broches D0 et D1). Le shield du module ne peut pas être enfiché directement : plusieurs de ses broches tombent sur la jauge de LED, le relais du chauffe-eau et la mesure du courant de Bastian.

**Premier essai sur la carte (10 décembre).** Bastian a intégré le pilote dans le programme de la carte, sans le modifier. Un cycle complet a réussi en 17 secondes :

| Étape | Résultat |
| --- | --- |
| démarrage | module identifié, réglage réseau présent, déjà inscrit sur le réseau : pas de relance radio |
| connexion chiffrée au broker (port 8884) | acceptée ; le mot de passe n'apparaît pas dans le journal de la carte |
| abonnement | planning de l'EMS du jour et ordre « chauffe-eau ON » reçus, transmis à l'application de la carte |
| publication de la disponibilité (`online`) | reçue dans Home Assistant à 11 h 16 |
| déconnexion | propre |

Pas encore vu sur la carte : l'envoi d'une vraie mesure du NILM et la confirmation de l'état du relais. Ils dépendent de l'application de la carte, que le pilote sait déjà servir (vérifié par les tests sur PC).

## Et pour des milliers de boîtiers ?

Le prototype ne compte qu'un boîtier, réglé à la main. Pour un vrai déploiement, plusieurs points changeraient. Ce sont des pistes, pas des essais :

- **Identité** : un compte par boîtier, créé en usine, avec des droits limités à ses sujets ; un mot de passe commun à tous les boîtiers serait un point faible. Si le module le permet (à vérifier), un certificat par boîtier remplacerait le mot de passe.
- **Sujets MQTT** : aujourd'hui, ils s'appellent `nilm/maison/…`, ce qui suppose une seule maison. Il faudrait un identifiant par boîtier dans le sujet, par exemple `nilm/<boîtier>/etat`, pour que chaque boîtier ne voie que ses propres messages.
- **Serveur** : un broker central dans le cloud ou chez l'opérateur, comme pour le prototype. Un serveur dans chaque maison demanderait un port ouvert ou un tunnel par maison, ce qui ne passe pas à l'échelle.
- **Gestion des SIM** : activation, suivi de la consommation et blocage à distance par le portail de l'opérateur, avec une alerte avant la fin du forfait.
- **Mise à jour à distance** : corriger le programme de la carte ou du module sans se déplacer (FOTA). C'est le point qui manque le plus au prototype.
- **Protocole** : LwM2M, sur UDP, est conçu pour gérer de grands parcs d'objets (configuration, mise à jour, supervision) et il est en général plus léger que MQTT sur TLS (non mesuré ici). Il faudrait vérifier ce que le ST87M01 propose et le comparer sur le kit.

## Limites et suite

**Limites**

- Tous les essais ont été faits sur le kit d'évaluation, relié au PC ou à la carte, à la fac et à domicile, jamais au tableau électrique d'une maison.
- Le volume par cycle est attribué aux essais d'après la taille des sessions sur le portail de l'opérateur ; le portail ne permet pas de relier une session à un essai avec certitude.
- La consommation électrique est une estimation, faute de matériel de mesure adapté.
- Deux comportements du module ne sont pas documentés par ST (abonnement générique et message de maintien) : nous les avons contournés, sans pouvoir les expliquer.

**Ce qui reste à faire**

1. Envoyer une vraie mesure du NILM et la confirmation du relais depuis la carte (avec Bastian).
2. Envoyer les données du compteur lues par la carte (avec Bastian).
3. Créer un compte par boîtier sur le broker (avec Mathieu).
4. Journées de mesure, puis démonstration (date à fixer).

## Petit lexique

| Terme | En clair |
| --- | --- |
| APN | nom du réseau de données auquel la SIM se connecte chez l'opérateur |
| Broker MQTT | serveur qui reçoit les petits messages des machines et les transmet à ceux qui les attendent |
| Cellule | zone couverte par une antenne de l'opérateur ; le module peut passer de l'une à l'autre |
| Certificat | carte d'identité numérique du serveur, que le module vérifie avant d'envoyer quoi que ce soit |
| Commande AT | ligne de texte envoyée au module pour lui donner un ordre ; il répond `OK` ou par un code d'erreur |
| dBm | unité de puissance du signal reçu : −44 dBm est très bon, −116 dBm est la limite du module |
| FOTA | mise à jour du programme à distance, par le réseau |
| Keep-alive | petit message envoyé régulièrement pour dire au serveur que la connexion est toujours vivante |
| LwM2M | protocole de gestion d'objets connectés (réglages, mise à jour, supervision) |
| Modbus | protocole de lecture et d'écriture des registres d'un appareil (onduleur, compteur), sur RS-485 ou TCP |
| NB-IoT | réseau mobile bas débit pour objets connectés, qui consomme très peu d'énergie |
| PSM | veille profonde du module : il consomme quelques µA, mais n'est plus joignable |
| *Retain* | le broker garde le dernier message d'un sujet et le donne à tout appareil qui se connecte ensuite |
| TIC | sortie d'information du compteur Linky (consommation, tarif en cours) |
| TLS | chiffrement de la connexion, le même que celui des sites en `https` |
| UART | liaison série à deux fils entre la carte et le module |

## Sources

- Étude des protocoles : [`docs/etude_protocoles_nbiot.md`](../etude_protocoles_nbiot.md), [`docs/adr/0002-nbiot-liaison-boitier-serveur.md`](../adr/0002-nbiot-liaison-boitier-serveur.md).
- Hébergement du broker : [`docs/hebergement_joignabilite.md`](../hebergement_joignabilite.md).
- Budget de données (estimations) : [`docs/budget_donnees_sim.md`](../budget_donnees_sim.md).
- Format des messages : [`docs/protocole_messages.md`](../protocole_messages.md).
- Scripts d'essai du kit (cycle, certificats, faux module) : [`firmware/tests_st87m01/README.md`](../../firmware/tests_st87m01/README.md).
- Pilote de la carte : [`firmware/nilm_carte/README.md`](../../firmware/nilm_carte/README.md).
- Port chiffré du module et fermeture du 1883 : [`cloud/README.md`](../../cloud/README.md).
- Documentation ST : datasheet du ST87M01, Design Guide v2.4, manuel des commandes AT, notes d'application MQTT, TLS et Startup, manuel du kit EVKITST87M01-2.
