/*
 * Application de la carte (partie C) : puissance mesurée -> NILM -> message de 15 minutes.
 *
 * Deux sources de puissance, au choix (SOURCE_PUISSANCE) :
 *   SOURCE_TIC : trames TIC (Linky ou simulateur) sur le port du ST-LINK, 9 600 bauds 8N1 ;
 *   SOURCE_VI  : mesure tension/courant de la carte (A0 = courant, A1 = tension, 4 000 échantillons/s).
 * Le modèle NILM tourne sur le Cortex-M55 (nilm_ia). Les messages MQTT partent par l'envoi groupé
 * (envoi_groupe.h) : une connexion par heure pour les mesures (MESURES_PAR_CONNEXION), tout de suite pour les
 * confirmations. Chaque connexion emporte aussi le niveau de la batterie (nilm/maison/batterie).
 */
#ifndef APPLI_NILM_H
#define APPLI_NILM_H

#include <stdint.h>

#define SOURCE_TIC 0
#define SOURCE_VI  1

/* ------------------------------------------------------------------ réglages */
#ifndef SOURCE_PUISSANCE
#define SOURCE_PUISSANCE SOURCE_TIC    /* SOURCE_VI quand la pince et l'adaptateur sont branchés */
#endif

#ifndef CAPTEURS_REELS
#define CAPTEURS_REELS 0                 /* 0 : volts sur le connecteur (test au GBF) ; 1 : pince et adaptateur */
#endif

/* 1 : ajoute « t=<durée du calcul>us » à la fin des lignes NILM (essais) ; 0 : message seul (envoi NB-IoT).
   Le choix processeur / NPU se fait dans nilm_ia.h (NILM_SUR_NPU). */
#ifndef NILM_AFFICHER_DUREE
#define NILM_AFFICHER_DUREE 1
#endif

/* Mesures de 15 minutes envoyées par connexion NB-IoT :
     4 : une connexion par heure, au quotidien (22 % du forfait de la SIM, docs/budget_donnees_sim.md) ;
     1 : une connexion toutes les 15 minutes, pour la démo et la journée de mesure (un ordre de Home Assistant
         arrive en 15 minutes au plus au lieu d'une heure). */
#ifndef MESURES_PAR_CONNEXION
#define MESURES_PAR_CONNEXION 4
#endif

/* Liaison MQTT : 1 = module ST87M01 sur USART3 (PD9 = D0 RX, PD8 = D1 TX, 115 200 bauds 8N1, kit relié par
   3 fils : D0, D1 par un diviseur 1 k / 2,2 k, GND) ; 0 = lignes « MQTT … » vers le PC sur le port du ST-LINK
   (essais sans module). */
#ifndef LIAISON_ST87M01
#define LIAISON_ST87M01 1
#endif

/* Essais du module au démarrage, avant le fonctionnement normal (résultats sur COM1) :
     0 : aucun ; 1 : réponse à AT ; 2 : AT puis un cycle complet (connexion TLS, « online » sur
     nilm/maison/dispo, déconnexion). */
#ifndef ESSAI_ST87M01
#define ESSAI_ST87M01 0
#endif

/* Durée maximale d'une connexion au broker, reprises comprises (ms). Au-delà, l'envoi groupé garde les mesures
   pour la connexion suivante. Avec les 30 s laissées à la déconnexion, 150 s tiennent dans le tampon de la TIC
   (64 ko, ~3 min de trames). */
#ifndef MODULE_BUDGET_MS
#define MODULE_BUDGET_MS 150000
#endif

/* 1 : recopie les échanges AT sur COM1 (lignes « ST87 … », jamais le mot de passe) ; 0 : silence. */
#ifndef JOURNAL_ST87M01
#define JOURNAL_ST87M01 1
#endif

/* Heure de départ en mode V/I (« SAAMMJJhhmmss », comme l'horodate TIC), tant que l'heure n'est pas connue.
   Une trame TIC valide, puis plus tard l'heure du réseau NB-IoT, remettent l'horloge à l'heure. */
#ifndef DEPART_HORODATE
#define DEPART_HORODATE "H261105000000"
#endif

void appli_init(void);                               /* après l'initialisation du port COM1, avant l'ADC */
void appli_pas(void);                                /* à appeler en boucle dans while (1) */
void appli_echantillon(uint16_t v_brut, uint16_t i_brut);   /* depuis l'interruption de l'ADC */
void appli_message_recu(const char *topic, const char *message); /* message MQTT reçu sur nilm/maison/cmd/+ */
void appli_octet_com1(uint8_t c);                    /* octet reçu sur COM1 : interruption de l'USART1 (essai sur PC) */

#endif
