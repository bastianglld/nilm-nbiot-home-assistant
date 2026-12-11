/*
 * Envoi groupé des messages MQTT de la carte (partie C).
 *
 * Ouvrir une connexion NB-IoT (TLS + MQTT) coûte bien plus cher que les messages eux-mêmes
 * (docs/budget_donnees_sim.md). La carte garde donc ses messages dans une file et ne se connecte que :
 *   - quand assez de messages de mesure attendent : ENVOI_MESURES_PAR_CONNEXION par défaut (4 messages de
 *     15 min = une heure), réglable avec envoi_cadence() (1 = une connexion toutes les 15 min, pour la démo) ;
 *   - tout de suite pour un message urgent (confirmation d'un relais, plus tard une alerte).
 * Chaque connexion envoie toute la file, dans l'ordre d'arrivée, un PUBLISH par message, puis le dernier état
 * gardé par envoi_etat() (niveau de la batterie) : cet état n'ouvre jamais de connexion à lui seul.
 *
 * Si la connexion ou une publication échoue (réseau absent), les messages non publiés restent en file :
 * nouvel essai au prochain message ajouté. La file est bornée (ENVOI_CAPACITE) : au-delà, le plus ancien
 * message est jeté et compté dans « perdus ».
 *
 * L'envoi passe par trois fonctions fournies par l'appelant (envoi_liaison_t) : aujourd'hui des lignes
 * vers le PC, demain le pilote AT du ST87M01 (partie B).
 *
 * Portable : ni HAL ni allocation dynamique.
 */
#ifndef ENVOI_GROUPE_H
#define ENVOI_GROUPE_H

#include <stdint.h>

#define ENVOI_TOPIC_MAX              48   /* caractères, sans le zéro final */
#define ENVOI_MESSAGE_MAX            50   /* limite du ST87M01 */
#define ENVOI_CAPACITE               16   /* messages en file : 4 h de mesures */
#define ENVOI_MESURES_PAR_CONNEXION  4    /* par défaut : une connexion par heure */

#define ENVOI_OK       0
#define ENVOI_REFUSE (-1)                 /* topic vide, ou topic ou message trop long */

/* Fonctions d'envoi fournies par l'appelant. */
typedef struct {
    int  (*ouvrir)(void);                                      /* 0 : connexion ouverte */
    int  (*publier)(const char *topic, const char *message);   /* 0 : message publié */
    void (*fermer)(uint16_t nb_publies);                       /* appelée après chaque ouverture réussie */
} envoi_liaison_t;

typedef struct {
    char    topic[ENVOI_TOPIC_MAX + 1];
    char    message[ENVOI_MESSAGE_MAX + 1];
    uint8_t urgent;
} envoi_message_t;

typedef struct {
    envoi_liaison_t liaison;
    envoi_message_t file[ENVOI_CAPACITE];   /* file circulaire */
    uint8_t  debut, nb;                     /* plus ancien message, nombre de messages en file */
    uint8_t  nb_mesures, nb_urgents;        /* dont mesures et messages urgents */
    uint8_t  mesures_par_connexion;         /* connexion quand autant de mesures attendent (envoi_cadence) */
    uint8_t  en_connexion;                  /* 1 pendant une connexion */
    uint8_t  retenues;                      /* envoi_retenir() en cours : un ajout n'ouvre pas de connexion */
    uint8_t  connexion_demandee;            /* un ajout retenu aurait ouvert une connexion */
    envoi_message_t etat;                   /* dernier état (envoi_etat), publié à la fin de chaque connexion */
    uint8_t  etat_a_publier;                /* 1 tant que ce dernier état n'est pas publié */
    /* compteurs (lisibles dans Live Expressions) */
    uint32_t connexions;                    /* connexions ouvertes */
    uint32_t echecs;                        /* ouvertures ou publications ratées */
    uint32_t publies, perdus, refuses;
} envoi_groupe_t;

void envoi_init(envoi_groupe_t *e, const envoi_liaison_t *liaison);

/* Nombre de mesures qui déclenchent une connexion : 4 = une par heure (défaut), 1 = une par quart d'heure.
   Ramené entre 1 et ENVOI_CAPACITE. Pris en compte au prochain message ajouté. */
void envoi_cadence(envoi_groupe_t *e, uint8_t mesures_par_connexion);

/* Message de mesure (nilm/maison/etat) : mis en file ; connexion quand assez de mesures attendent.
   Renvoie ENVOI_OK, ou ENVOI_REFUSE (message non gardé). */
int envoi_mesure(envoi_groupe_t *e, const char *topic, const char *message);

/* Dernier état connu (nilm/maison/batterie) : remplace le précédent, n'ouvre pas de connexion, et part à la fin
   de la prochaine connexion (après la file). Gardé pour la suivante si sa publication échoue.
   Renvoie ENVOI_OK, ou ENVOI_REFUSE (état précédent gardé). */
int envoi_etat(envoi_groupe_t *e, const char *topic, const char *message);

/* Message urgent (nilm/maison/cmd/<appareil>/etat, alerte) : connexion tout de suite, qui envoie toute la file.
   Pendant une connexion (message reçu puis confirmé), il part dans la même connexion. */
int envoi_urgent(envoi_groupe_t *e, const char *topic, const char *message);

/* Connexion tout de suite, quel que soit le contenu de la file. Renvoie le nombre de messages publiés. */
int envoi_vider(envoi_groupe_t *e);

/* Retenue : entre envoi_retenir() et envoi_relacher(), un ajout qui ouvrirait une connexion la demande
   seulement ; envoi_relacher() l'ouvre quand la dernière retenue est levée (une seule connexion pour tout).
   Sert à faire partir ensemble les confirmations d'une même minute, et à ne pas se connecter tant que la carte
   rattrape un retard de trames TIC. Les retenues peuvent s'imbriquer. Pendant une connexion, un message
   retenu part dans la connexion en cours, comme sans retenue. envoi_relacher() renvoie le nombre de messages
   publiés. */
void envoi_retenir(envoi_groupe_t *e);
int  envoi_relacher(envoi_groupe_t *e);

#endif
