# Volet flexibilité : consommer quand l'électricité coûte le moins cher

Partie C du projet (Bastian Guilloud), 2 décembre 2026.

## En bref

Le boîtier ne fait pas que mesurer. Il fait aussi chauffer le chauffe-eau et charger une batterie domestique aux heures où l'électricité coûte le moins cher ; la batterie rend ensuite cette énergie aux heures chères. Chaque jour à 13 h 30, un programme du serveur, l'EMS, prépare le planning du lendemain à partir des prix publiés. Le boîtier l'applique ensuite heure par heure avec ses relais.

- **Économie** : sur un hiver simulé avec les vrais prix, la facture d'électricité de la maison (hors abonnement) baisse de 6 à 15 % selon l'offre (15 % avec Tempo), par rapport à un chauffe-eau sur contacteur heures creuses sans batterie. La maison ne manque jamais d'eau chaude.
- **Sans batterie**, piloter le chauffe-eau rapporte peu : environ 1 % avec les offres heures creuses et Tempo, 6,5 % avec le prix du marché. Le bon choix d'offre pèse davantage : environ 114 € par an pour la maison étudiée.
- **Validé sur la carte** le 2 décembre 2026 : un vrai planning calculé par l'EMS sur le serveur a été appliqué par le boîtier, heure par heure.
- **Reste à faire** : transmettre ce planning par le réseau NB-IoT (pour les essais, c'est le PC qui le transmet à la carte), puis mesurer le gain sur une journée complète.

## Pourquoi la flexibilité

**La demande.** Le sujet de STMicroelectronics prévoit une deuxième phase : récupérer les signaux de prix de l'électricité (heures pleines et creuses, prix du marché) et décaler la consommation, ou commander certains équipements, lors des pics de prix. En réponse à notre diaporama, Éric Djakam nous a demandé d'approfondir ce cas d'usage dans une maison : adapter la consommation au coût de l'électricité du moment, en particulier pour le chauffe-eau et une batterie domestique.

**L'idée.** Le prix du kWh n'est pas le même à toute heure, ni tous les jours. Certains appareils n'ont pas besoin de fonctionner à un moment précis : on peut les faire tourner quand l'électricité est bon marché, sans que la famille s'en aperçoive. C'est ce qu'on appelle la flexibilité.

| Appareil | Pourquoi il est flexible | Comment on le pilote |
| --- | --- | --- |
| Chauffe-eau | c'est une réserve : l'eau chauffée la nuit reste chaude le lendemain | relais commandé par le boîtier |
| Batterie domestique | elle stocke l'électricité achetée bon marché et la rend aux heures chères | relais commandé par le boîtier ; dans le démonstrateur, batterie virtuelle de 5 kWh |
| Lave-linge, lave-vaisselle | l'heure de départ peut souvent attendre | heure de départ conseillée sur le téléphone |

Le chauffe-eau est le meilleur candidat : un ballon de 200 litres dont l'eau est réchauffée de 40 °C stocke environ 9 kWh, et il existe déjà dans beaucoup de logements.

## Comment ça marche

Trois acteurs se partagent le travail : le boîtier à la maison, le serveur sur internet, et Home Assistant sur l'écran et le téléphone. Pour les essais, le compteur Linky est simulé par un PC.

![La chaîne complète ; en couleur, le trajet du planning](../figures/chaine_flexibilite.png)

Le boîtier mesure et exécute, le serveur réfléchit. Le planning n'a besoin de voyager qu'une fois par jour : si la liaison est coupée, le boîtier applique le planning déjà reçu, puis passe en mode secours. Les mesures partent une fois par heure, par paquets de quatre.

## Le prix de l'électricité

Les heures de la journée n'ont pas toutes le même prix, et l'écart dépend de l'offre choisie. L'EMS sait travailler avec quatre offres. Tarifs EDF TTC au 1er août 2026 pour un compteur de 6 kVA, abonnement non compris :

| Offre | Principe | Prix du kWh |
| --- | --- | --- |
| Base | un seul prix, à toute heure | 0,2001 € |
| Heures pleines / heures creuses | moins cher la nuit, de 22 h à 6 h | 0,1589 € la nuit, 0,2142 € le jour |
| Tempo | le prix dépend de la couleur du jour (environ 300 jours bleus, 43 blancs et 22 rouges par an) ; la couleur du lendemain est publiée vers 11 h | bleu : 0,1356 € / 0,1654 € ; blanc : 0,1536 € / 0,1921 € ; rouge : 0,1615 € / **0,7295 €** (nuit / jour) |
| Prix du marché (« spot ») | un prix par quart d'heure, connu la veille vers 13 h (l'EMS en fait la moyenne par heure) | prix du marché, plus environ 0,085 € par kWh pour l'acheminement, les taxes et la marge du fournisseur (valeur supposée), puis la TVA |

Le cas le plus parlant est Tempo : en heures pleines d'un jour rouge, le kWh coûte plus de 4 fois le prix de la nuit. C'est là que la flexibilité rapporte le plus.

Les prix sont téléchargés automatiquement par le serveur : la couleur Tempo sur api-couleur-tempo.fr, le prix du marché sur Energy-Charts. Home Assistant lit la couleur Tempo à la même source et affiche le même prix Tempo que l'EMS, pour que le coût affiché à l'écran et le planning parlent de la même chose.

## Le planning du lendemain

Chaque jour à 13 h 30, quand les prix du lendemain sont connus, l'EMS décide heure par heure ce que feront les appareils le lendemain. Il suit des règles simples, faciles à vérifier :

- **Chauffe-eau** : l'EMS autorise d'abord l'heure la moins chère, puis la suivante, et s'arrête dès que le ballon ne risque plus de manquer d'eau chaude de la journée. Il chauffe donc juste assez, aux heures les moins chères. Ballon simulé : 7 kWh d'eau chaude au plus (environ 150 litres), résistance de 2 kW, 5 kWh d'eau chaude consommés par jour, aux heures habituelles de douche et de vaisselle.
- **Batterie** : elle se charge pendant les 2 heures les moins chères, puis se décharge aux heures les plus chères, seulement si l'écart de prix couvre ses pertes (environ 10 % sur un aller-retour). Sinon, elle reste au repos. Elle ne fournit jamais plus que ce que la maison consomme : pas de revente au réseau. Batterie simulée : 5 kWh, 2,5 kW, réserve de 0,5 kWh jamais utilisée.
- **Lave-linge et lave-vaisselle** : l'EMS cherche l'heure de départ la moins chère et l'envoie comme conseil.

**Le message envoyé au boîtier.** Le planning tient en un message de 32 caractères. Le module NB-IoT n'accepte pas plus de 50 caractères, et chaque octet envoyé coûte du forfait et de l'énergie. Exemple réel, publié par l'EMS le 2 décembre 2026 pour le 3 décembre :

```
0312;W;000003;002AAAAAA005;22;22
```

| Morceau | Signification |
| --- | --- |
| `0312` | le planning vaut pour le 3 décembre |
| `W` | jour Tempo blanc |
| `000003` | chauffe-eau autorisé de 0 h à 2 h (24 cases oui ou non, une par heure, écrites en hexadécimal) |
| `002AAAAAA005` | batterie : charge de 0 h à 2 h, repos de 2 h à 6 h, décharge de 6 h à 19 h, repos ensuite (une case par heure : repos, charge ou décharge) |
| `22;22` | lave-linge et lave-vaisselle conseillés à 22 h |

Le serveur garde ce message en mémoire (*retain*) : le boîtier le reçoit à sa prochaine connexion, même s'il dormait au moment de l'envoi. Trois règles de priorité s'appliquent sur la carte :

1. un ordre donné depuis Home Assistant passe avant tout, jusqu'au prochain changement prévu par le planning ;
2. sinon, la carte suit le planning du jour ;
3. sans planning pour ce jour, elle passe en **mode secours** : chauffe-eau en heures creuses, batterie au repos.

## Résultats en simulation

Pour chiffrer le gain avant d'avoir une maison équipée, nous avons rejoué 107 jours d'hiver (du 12 novembre au 28 février, dont 21 jours rouges) avec les vrais prix de 2024-2025. Ces prix sont appliqués à la consommation mesurée en 2013-2014 dans une maison anglaise du jeu de données public UK-DALE. Le chauffe-eau (5 kWh d'eau chaude par jour) et la batterie (5 kWh) sont simulés. La référence est la solution la plus courante en France : un chauffe-eau sur contacteur heures creuses, sans batterie.

| Offre | Contacteur heures creuses | Avec l'EMS | Économie |
| --- | --- | --- | --- |
| Heures pleines / creuses | 2,84 €/jour | 2,67 €/jour | 6 % |
| Tempo | 3,31 €/jour | 2,80 €/jour | 15 % |
| Prix du marché | 3,56 €/jour | 3,14 €/jour | 12 % |

Coût de l'électricité de toute la maison par jour, abonnement non compris. Dans aucun scénario la maison ne manque d'eau chaude.

Ce qu'il faut retenir :

- **La batterie fait l'essentiel du gain**, surtout avec Tempo : elle évite d'acheter à 0,73 €/kWh pendant les heures pleines des jours rouges, soit environ 50 € sur l'hiver. Ce chiffre ne compte ni son prix d'achat (plusieurs milliers d'euros) ni son usure : seule, elle n'est pas rentable pour cette maison. Elle prend son sens avec des panneaux solaires, ou si elle existe déjà.
- **Pour le chauffe-eau, le contacteur heures creuses fait déjà presque tout.** Le piloter heure par heure ne fait baisser la facture que d'environ 1 % de plus avec les offres heures creuses et Tempo. Le vrai gain consiste à éviter les heures pleines : un chauffe-eau sur simple thermostat alourdit la facture de 14 à 29 % par rapport au contacteur. Le pilotage fin devient utile avec le prix du marché (6,5 % de moins sur la facture en pilotant le chauffe-eau seul, sans batterie), car les heures bon marché ne tombent pas toujours la nuit.
- **Des règles simples suffisent.** Elles atteignent 74 à 84 % de l'économie maximale, celle d'un calcul qui connaîtrait à l'avance tous les prix et toutes les consommations de l'hiver. Elles font même un peu mieux qu'un optimiseur qui doit prévoir la consommation du lendemain.
- **Les machines rapportent peu, mais sans matériel.** Lancer le lave-linge à l'heure conseillée réduit son coût de 25 % (heures creuses) à 52 % (Tempo), soit quelques euros par hiver, car ces appareils consomment peu au total. Un simple conseil sur le téléphone suffit.
- **L'EMS conseille aussi l'offre.** Une fois par semaine, il analyse les habitudes du foyer et compare les offres sur une année complète. Pour la maison étudiée, il conseille de passer à Tempo : environ 1 066 € par an au lieu de 1 180 € en Base, abonnement compris. Ces conseils s'affichent dans Home Assistant.

## Validation sur la carte

Le démonstrateur reproduit la maison sur la paillasse :

- la carte NUCLEO-N657X0-Q ;
- deux relais, pour le chauffe-eau et la batterie, avec chacun une LED témoin ;
- une jauge de 5 LED, qui montre le niveau d'une batterie virtuelle de 5 kWh (mêmes paramètres que l'EMS).

Le compteur Linky est remplacé par un script du PC qui envoie les mêmes trames d'information (TIC). Il va 120 fois plus vite : une heure dure 30 secondes, une nuit 6 minutes. La maison consomme 800 W en continu.

**2 décembre : le vrai planning de l'EMS.** Le planning calculé ce jour-là par l'EMS sur le serveur, avec la vraie couleur Tempo du lendemain (`0312;W;000003;002AAAAAA005;22;22`), est transmis à la carte à 23 h 50. Le niveau de la batterie est celui que la carte envoie à chaque connexion pour Home Assistant ; la jauge de LED suit le même niveau.

| Heure | Ce que fait la carte | Niveau de la batterie |
| --- | --- | --- |
| 23 h | pas de planning pour ce jour : mode secours, chauffe-eau en heures creuses | 50 % |
| 23 h 50 | planning reçu | |
| 0 h | chauffe-eau autorisé, batterie en charge | |
| 2 h | chauffe-eau coupé, batterie au repos | 100 % |
| 6 h | décharge : la batterie alimente la maison | 94 % à 6 h 21, puis 78, 61, 44, 28 et 11 % d'heure en heure |
| vers 11 h 30 | réserve atteinte : la batterie ne descend plus | 10 % |
| 19 h | fin de la décharge prévue, batterie au repos | 10 % |

Tout est conforme au planning, jusqu'à la fin de la décharge à 19 h. Pourquoi une décharge prévue jusqu'à 19 h, alors que la batterie atteint sa réserve vers 11 h 30 ? L'EMS n'avait encore aucune mesure de cette maison : il a supposé 350 W de consommation et réparti la décharge sur 13 heures. La maison d'essai consomme 800 W, donc la batterie se vide plus vite. Avec les vraies mesures de la carte, l'EMS ajustera cette durée.

Le 27 novembre et le matin du 2 décembre, un planning d'essai de jour rouge avait déjà donné le même comportement : charge de 0 h à 2 h, décharge à partir de 6 h, jauge de 50 % à 90 %, puis redescente jusqu'à 30 % à 10 h 13.

La chaîne complète est donc validée, du serveur jusqu'aux relais, à une exception près : entre le serveur et la carte, le planning est encore transmis par le PC d'essai (câble USB) au lieu de passer par le module NB-IoT.

## Limites et suite

**Limites des résultats**

- La maison simulée est anglaise et chauffée au gaz ; le chauffe-eau et la batterie sont simulés.
- Les économies du pilotage ne sont calculées que sur l'hiver, qui contient presque tous les jours rouges : il ne faut pas les extrapoler à l'année. La comparaison des offres, elle, porte sur une année complète.
- Le prix d'achat et l'usure de la batterie ne sont pas comptés.
- Pour l'offre au prix du marché, les 0,085 € par kWh ajoutés au prix du marché (acheminement, taxes, marge du fournisseur) sont une valeur supposée.
- Le niveau du ballon à minuit est fixé à 60 % ; il faudrait le mesurer.
- Chaque mesure du NILM décrit le quart d'heure d'il y a 2 h 10 à 2 h 20, car le modèle a besoin de voir la suite de la courbe pour reconnaître un appareil ; l'envoi groupé ajoute jusqu'à une heure. C'est sans effet sur le planning, préparé la veille.

**Ce qui reste à faire**

1. Faire passer le planning par le module NB-IoT, avec Merveil (partie B, module NB-IoT), la semaine du 7 décembre.
2. Décider qui commande le chauffe-eau. Aujourd'hui, l'automatisation de Home Assistant qui coupe le chauffe-eau en heures pleines et le rallume en heures creuses envoie aussi un ordre chaque soir à 22 h : le chauffe-eau chauffe alors de 22 h à 2 h au lieu de 0 h à 2 h. Proposition : laisser le chauffe-eau à l'EMS seul.
3. Choisir la fréquence de connexion du boîtier : une fois par heure au quotidien (22 à 31 % du forfait de 50 Mo sur 6 mois, estimation à confirmer), toutes les 15 minutes pendant la démonstration, pour qu'un ordre donné depuis le téléphone arrive vite.
4. Essayer le prix du marché depuis le serveur (seul Tempo l'a été).
5. Journée complète et mesure du gain (semaines du 14 et du 21 décembre) : comparer, sur le démonstrateur, l'EMS et le contacteur heures creuses.

## Petit lexique

| Terme | En clair |
| --- | --- |
| Broker MQTT | le serveur qui reçoit les petits messages des machines et les transmet à ceux qui les attendent, comme une boîte aux lettres |
| Contacteur heures creuses | interrupteur du tableau électrique, commandé par le compteur, qui n'alimente le chauffe-eau qu'en heures creuses |
| EMS | *Energy Management System*, gestionnaire d'énergie : le programme du serveur qui calcule le planning et les conseils |
| Heures creuses, heures pleines | les heures moins chères (ici de 22 h à 6 h) et les heures plus chères d'une offre à deux prix |
| Home Assistant | logiciel libre de maison connectée : tableaux de bord, commandes et notifications sur l'écran et le téléphone |
| kWh | unité d'énergie facturée : un appareil de 1 000 W qui fonctionne une heure consomme 1 kWh |
| NB-IoT | réseau mobile bas débit pour objets connectés, qui consomme très peu d'énergie |
| NILM | reconnaissance des appareils en marche à partir de la seule consommation totale de la maison |
| Prix spot | prix de l'électricité sur le marché de gros, fixé la veille par quart d'heure |
| Relais | interrupteur commandé électriquement par la carte |
| *Retain* | le broker garde le dernier message d'un sujet et le donne à tout appareil qui se connecte ensuite |
| Tempo | offre d'EDF où le prix dépend de la couleur du jour : bleu, blanc ou rouge |
| TIC | sortie d'information du compteur Linky (consommation, tarif en cours) |

## Sources

- Programme de l'EMS et résultats en simulation : [`flexibilite/README.md`](../../flexibilite/README.md), [`flexibilite/ems_serveur.py`](../../flexibilite/ems_serveur.py).
- Analyse détaillée des prix et du planning : [`nilm/notebooks/semaine08_prix_planning.ipynb`](../../nilm/notebooks/semaine08_prix_planning.ipynb).
- Habitudes du foyer et conseil d'offre : [`nilm/notebooks/semaine09_profils_usage.ipynb`](../../nilm/notebooks/semaine09_profils_usage.ipynb), [`nilm/notebooks/semaine10_ems_serveur.ipynb`](../../nilm/notebooks/semaine10_ems_serveur.ipynb).
- Format des messages : [`docs/protocole_messages.md`](../protocole_messages.md) ; volume de données NB-IoT : [`docs/budget_donnees_sim.md`](../budget_donnees_sim.md).
- Essais sur la carte : [`firmware/pilotage/README.md`](../../firmware/pilotage/README.md).
- Installation de l'EMS sur le serveur et essai du 2 décembre : [`flexibilite/deploiement/README.md`](../../flexibilite/deploiement/README.md).
- Prix Tempo dans Home Assistant : [`homeassistant/README.md`](../../homeassistant/README.md).
