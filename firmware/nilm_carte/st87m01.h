/* Pilote du module NB-IoT ST87M01 pour la carte (partie B, Merveil).
 *
 * Reprend le cycle validé sur le kit EVKITST87M01-2 (firmware/tests_st87m01/cycle_st87m01.py,
 * essais du 26 et du 27 novembre 2026) : connexion au broker en TLS, publication, abonnement aux
 * topics exacts, lecture des commandes retenues, déconnexion ; reprise en cas d'erreur.
 *
 * Il fournit les trois fonctions attendues par l'envoi groupé (envoi_groupe.h) :
 *   st87_ouvrir()  -> envoi_liaison_t.ouvrir   (connexion, abonnement, commandes retenues)
 *   st87_publier() -> envoi_liaison_t.publier  (AT#MQTTPUB, message entre guillemets)
 *   st87_fermer()  -> envoi_liaison_t.fermer   (AT#MQTTDISC)
 *
 * Indépendant du matériel : la liaison série et l'horloge passent par st87_es_t (HAL sur la carte,
 * faux module sur PC, voir tests/test_st87m01_c.py).
 *
 * Commandes reçues : les #MQTTRECV lus pendant st87_ouvrir() sont gardés, puis transmis à
 * es.message_recu() au premier st87_publier() (ou à st87_fermer()). À ce moment, l'envoi groupé est
 * « en connexion » : une confirmation de relais ajoutée par envoi_urgent() part dans la même
 * connexion, au lieu d'en rouvrir une pendant l'ouverture.
 *
 * Règles tirées des essais :
 * - une commande à la fois, en attendant sa réponse ;
 * - message entre guillemets (le « ; » sépare deux commandes AT) ; paramètres de AT#MQTTPUB :
 *   topic, message, nombre d'essais, QoS, retain ;
 * - abonnements aux topics exacts : avec un joker (+), le module acquitte sans afficher #MQTTRECV ;
 * - AT#MQTTCONNECT n'accepte qu'une adresse IP : en TLS, le certificat du broker doit la contenir
 *   (port 8884, autorité de l'équipe chargée dans le profil de sécurité) ;
 * - après un échec : un ping vérifie le réseau ; sans réponse, AT+CFUN=0 puis AT+CFUN=1 et ~30 s
 *   d'attente ; si le réseau répond, la pile MQTT est sans doute bloquée : AT#RESET=1 (jamais
 *   AT#RESET=0), puis connexion de données ;
 * - le ping n'est envoyé qu'après un échec (données et batterie).
 */
#ifndef ST87M01_H
#define ST87M01_H

#include <stddef.h>
#include <stdint.h>

#define ST87_LIGNE_MAX    160   /* une ligne du module (#MQTTRECV : topic 48 + message 50 + en-tête) */
#define ST87_TOPIC_MAX     48
#define ST87_MESSAGE_MAX   50
#define ST87_RECUS_MAX      4   /* commandes gardées entre l'ouverture et la première publication */
#define ST87_ABONNEMENTS_MAX 4

enum { ST87_OK = 0, ST87_ERREUR = -1, ST87_DELAI = -2, ST87_REFUSE = -3 };

/* Entrées-sorties fournies par l'appelant. */
typedef struct {
    int      (*ecrire)(const char *texte);                       /* 0 si envoyé au module */
    int      (*lire_ligne)(char *ligne, size_t taille, uint32_t delai_ms); /* 1 : une ligne ; 0 : délai écoulé */
    uint32_t (*maintenant_ms)(void);
    void     (*attendre_ms)(uint32_t ms);
    void     (*message_recu)(const char *topic, const char *message);  /* commande reçue (peut être NULL) */
    void     (*journal)(const char *texte);                       /* trace (peut être NULL) */
} st87_es_t;

typedef struct {
    const char *broker;          /* adresse IP (le module ne résout pas de nom) */
    uint16_t    port;            /* 8884 en TLS, 1883 en clair */
    uint8_t     tls;             /* 1 : socket liée au profil de sécurité */
    uint8_t     profil_tls;      /* profil où l'autorité a été chargée (AT#TLSCERTADD) */
    const char *client;          /* identifiant MQTT, 25 caractères au plus */
    const char *utilisateur;     /* 25 caractères au plus */
    const char *mdp;             /* 50 caractères au plus ; jamais écrit dans le journal */
    const char *apn;             /* "eapn1.net" */
    const char *abonnements[ST87_ABONNEMENTS_MAX];   /* topics exacts, sans joker ; NULL pour finir */
    uint16_t    keepalive_s;     /* 120 */
    uint32_t    attente_commandes_ms;  /* lecture des #MQTTRECV après l'abonnement (5000) */
    uint32_t    attente_attache_ms;    /* attente maximale de #IPCFG: 5,0,1 (180000) */
    uint32_t    attente_reseau_ms;     /* pause après #IPCFG avant le ping (30000) */
    uint32_t    attente_reset_ms;      /* pause après AT#RESET=1 (15000) */
    uint8_t     relances_reseau;       /* relances AT+CFUN au plus (2) */
    uint8_t     reprises;              /* reprises au plus d'une ouverture ratée (2) */
    uint8_t     attente_ping_s;        /* délai du ping de vérification, en s (120) */
} st87_config_t;

typedef struct {   /* pour le suivi sur la carte (affichés avec les autres compteurs) */
    uint16_t connexions, echecs, reprises, relances_radio, remises_a_zero, recus_total, recus_perdus;
} st87_compteurs_t;

typedef struct {
    char topic[ST87_TOPIC_MAX + 1];
    char message[ST87_MESSAGE_MAX + 1];
} st87_recu_t;

typedef struct {
    st87_es_t     es;
    st87_config_t cfg;
    int           socket;        /* numéro de socket, -1 si aucune */
    uint8_t       pret;          /* connexion de données vérifiée depuis le démarrage */
    uint8_t       connecte;      /* connexion MQTT ouverte */
    uint8_t       echec_tcp;     /* #TCPSENDFAIL vu pendant la dernière commande */
    uint8_t       pile_bloquee;  /* publication ratée : AT#RESET=1 avant la prochaine connexion */
    uint8_t       broker_injoignable;  /* ouverture abandonnée alors qu'Internet répond (2152 du 10 déc.) */
    int           derniere_erreur;   /* code de +CME ERROR, 0 si aucun */
    int           erreur_connexion;  /* code de la dernière connexion au broker ratée */
    st87_recu_t   recus[ST87_RECUS_MAX];
    uint8_t       nb_recus;
    char          ligne[ST87_LIGNE_MAX];
    st87_compteurs_t cpt;
} st87_t;

/* Valeurs par défaut (port 8884 en TLS, profil 2, keep-alive 120 s, délais des essais). */
void st87_config_defaut(st87_config_t *c);

void st87_init(st87_t *m, const st87_es_t *es, const st87_config_t *cfg);

/* Réveille le module, coupe sa veille sur la liaison série, vérifie l'APN et la connexion de données
   (AT+CFUN=0 puis 1 si besoin). Appelée par st87_ouvrir() si nécessaire. */
int st87_demarrer(st87_t *m);

/* Connexion au broker, abonnement aux topics exacts, lecture des commandes retenues.
   En cas d'échec : vérification du réseau, reprise, nouvel essai (cfg.reprises fois au plus). */
int st87_ouvrir(void);
int st87_ouvrir_m(st87_t *m);

/* Publie un message (QoS 1, 3 essais, sans retain). Transmet d'abord les commandes reçues. */
int st87_publier_m(st87_t *m, const char *topic, const char *message);

/* Déconnexion (AT#MQTTDISC ferme aussi la socket) ; transmet les commandes reçues restantes. */
void st87_fermer_m(st87_t *m, uint16_t nb_publies);

/* Pour l'envoi groupé, qui appelle des fonctions sans argument : le pilote utilisé par
   st87_ouvrir / st87_publier / st87_fermer est celui donné ici. */
void st87_choisir(st87_t *m);
int  st87_publier(const char *topic, const char *message);
void st87_fermer(uint16_t nb_publies);

const st87_compteurs_t *st87_compteurs(const st87_t *m);
size_t st87_taille(void);   /* sizeof(st87_t), pour les tests sur PC */

#endif
