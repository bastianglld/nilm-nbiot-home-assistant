/* Pilote du module NB-IoT ST87M01 – voir st87m01.h */
#include "st87m01.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONTEXTE 5

static st87_t *pilote;   /* pour les fonctions sans argument de l'envoi groupé */

/* ------------------------------------------------------------------ outils */

static void tracer(st87_t *m, const char *sens, const char *texte)
{
    if (!m->es.journal) return;
    char l[ST87_LIGNE_MAX + 8];
    snprintf(l, sizeof l, "%s %s", sens, texte);
    m->es.journal(l);
}

/* comparaison sans tenir compte des majuscules (le module répond « EAPN1.NET ») */
static int meme_debut(const char *s, const char *debut)
{
    for (; *debut; s++, debut++) {
        char a = *s, b = *debut;
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (char)(b - 32);
        if (a != b) return 0;
    }
    return 1;
}

static int commence(const char *s, const char *debut)
{
    return strncmp(s, debut, strlen(debut)) == 0;
}

/* temps écoulé depuis t0, sans souci de débordement du compteur */
static uint32_t ecoule(st87_t *m, uint32_t t0)
{
    return (uint32_t)(m->es.maintenant_ms() - t0);
}

/* « #MQTTRECV: topic,message » -> gardé pour être transmis pendant la connexion */
static void garder_recu(st87_t *m, const char *ligne)
{
    const char *corps = strchr(ligne, ':');
    if (!corps) return;
    corps++;
    while (*corps == ' ') corps++;
    const char *virgule = strchr(corps, ',');
    if (!virgule) return;
    size_t lt = (size_t)(virgule - corps);
    const char *msg = virgule + 1;
    while (*msg == ' ') msg++;
    m->cpt.recus_total++;
    if (lt == 0 || lt > ST87_TOPIC_MAX || strlen(msg) > ST87_MESSAGE_MAX || m->nb_recus == ST87_RECUS_MAX) {
        m->cpt.recus_perdus++;
        return;
    }
    st87_recu_t *r = &m->recus[m->nb_recus++];
    memcpy(r->topic, corps, lt);
    r->topic[lt] = 0;
    strcpy(r->message, msg);
}

static void transmettre_recus(st87_t *m)
{
    /* copie : message_recu peut publier (confirmation), donc relire des #MQTTRECV */
    while (m->nb_recus > 0) {
        st87_recu_t r = m->recus[0];
        memmove(&m->recus[0], &m->recus[1], (size_t)(m->nb_recus - 1) * sizeof(st87_recu_t));
        m->nb_recus--;
        if (m->es.message_recu) m->es.message_recu(r.topic, r.message);
    }
}

/* Lignes spontanées utiles, quelle que soit la commande en cours. */
static void noter_spontane(st87_t *m, const char *l)
{
    if (commence(l, "#MQTTRECV:")) garder_recu(m, l);
    else if (commence(l, "#TCPSENDFAIL")) m->echec_tcp = 1;
    else if (commence(l, "#MQTTDISC")) m->connecte = 0;   /* le broker a fermé la connexion */
}

/* Envoie une commande et attend OK, ERROR ou +CME ERROR. La ligne qui commence par `prefixe`
   (si non NULL) est copiée dans `reponse`. Renvoie ST87_OK, ST87_ERREUR ou ST87_DELAI. */
static int commande(st87_t *m, const char *cmd, uint32_t delai_ms, const char *prefixe,
                    char *reponse, size_t taille)
{
    char envoi[ST87_LIGNE_MAX + 2];
    snprintf(envoi, sizeof envoi, "%s\r", cmd);
    if (reponse && taille) reponse[0] = 0;
    m->derniere_erreur = 0;
    m->echec_tcp = 0;
    tracer(m, ">>", commence(cmd, "AT#MQTTCONNECT=") ? "AT#MQTTCONNECT=..." : cmd);  /* jamais le mot de passe */
    if (m->es.ecrire(envoi) != 0) return ST87_ERREUR;
    uint32_t t0 = m->es.maintenant_ms();
    while (ecoule(m, t0) < delai_ms) {
        if (!m->es.lire_ligne(m->ligne, sizeof m->ligne, delai_ms - ecoule(m, t0))) break;
        char *l = m->ligne;
        if (l[0] == 0 || commence(l, "AT")) continue;          /* ligne vide ou écho */
        tracer(m, "<<", l);
        if (strcmp(l, "OK") == 0) return m->echec_tcp ? ST87_ERREUR : ST87_OK;
        if (strcmp(l, "ERROR") == 0) return ST87_ERREUR;
        if (commence(l, "+CME ERROR:")) {
            m->derniere_erreur = atoi(l + 11);
            return ST87_ERREUR;
        }
        if (prefixe && reponse && commence(l, prefixe) && reponse[0] == 0) {
            strncpy(reponse, l, taille - 1);
            reponse[taille - 1] = 0;
        }
        noter_spontane(m, l);
    }
    return ST87_DELAI;
}

/* Attend une ligne qui commence par `motif` ; garde au passage les #MQTTRECV. 1 si trouvée. */
static int attendre_ligne(st87_t *m, const char *motif, uint32_t delai_ms)
{
    uint32_t t0 = m->es.maintenant_ms();
    while (ecoule(m, t0) < delai_ms) {
        if (!m->es.lire_ligne(m->ligne, sizeof m->ligne, delai_ms - ecoule(m, t0))) return 0;
        if (m->ligne[0] == 0) continue;
        tracer(m, "<<", m->ligne);
        if (motif && commence(m->ligne, motif)) return 1;
        noter_spontane(m, m->ligne);
    }
    return 0;
}

/* deuxième champ d'une réponse « +XXX: a,b,... » (guillemets retirés) */
static int champ(const char *ligne, int rang, char *val, size_t taille)
{
    const char *p = strchr(ligne, ':');
    if (!p) return 0;
    p++;
    for (int i = 0; i < rang; i++) {
        p = strchr(p, ',');
        if (!p) return 0;
        p++;
    }
    while (*p == ' ' || *p == '"') p++;
    size_t n = 0;
    while (p[n] && p[n] != ',' && p[n] != '"' && n < taille - 1) n++;
    memcpy(val, p, n);
    val[n] = 0;
    return 1;
}

/* ------------------------------------------------------------------ connexion de données */

static int relancer_radio(st87_t *m)
{
    m->cpt.relances_radio++;
    m->connecte = 0;
    m->socket = -1;
    commande(m, "AT+CFUN=0", 15000, NULL, NULL, 0);
    if (commande(m, "AT+CFUN=1", 15000, NULL, NULL, 0) != ST87_OK) return ST87_ERREUR;
    return attendre_ligne(m, "#IPCFG: 5,0,1", m->cfg.attente_attache_ms) ? ST87_OK : ST87_DELAI;
}

/* un ping, délai cfg.attente_ping_s (120 s par défaut) : 1 si une réponse revient */
static int reseau_ok(st87_t *m)
{
    char rep[64], cmd[48];
    unsigned s = m->cfg.attente_ping_s ? m->cfg.attente_ping_s : 120;
    snprintf(cmd, sizeof cmd, "AT#IPPING=5,8.8.8.8,%u,10,1", s);
    if (commande(m, cmd, (s + 15u) * 1000u, "#IPPING:", rep, sizeof rep) != ST87_OK) return 0;
    char recus[8];
    return champ(rep, 1, recus, sizeof recus) && atoi(recus) > 0;
}

/* AT+CFUN=0 puis 1, ~30 s, ping ; cfg.relances_reseau fois au plus */
static int retablir_reseau(st87_t *m)
{
    for (uint8_t i = 0; i < m->cfg.relances_reseau; i++) {
        if (relancer_radio(m) == ST87_OK) {
            m->es.attendre_ms(m->cfg.attente_reseau_ms);
            if (reseau_ok(m)) return 1;
        }
    }
    return 0;
}

int st87_demarrer(st87_t *m)
{
    char rep[96];
    int ok = 0;
    for (int i = 0; i < 4 && !ok; i++)          /* la première commande peut ne faire que réveiller le module */
        ok = commande(m, "AT", 3000, NULL, NULL, 0) == ST87_OK;
    if (!ok) return ST87_DELAI;
    commande(m, "AT#SLEEPMODE=0", 3000, NULL, NULL, 0);
    /* l'APN s'est effacé une fois (25 nov) : on le vérifie, et on le réécrit si besoin */
    commande(m, "AT+CGDCONT?", 3000, "+CGDCONT: 5,", rep, sizeof rep);
    char type[8], apn[48];
    int apn_bon = champ(rep, 1, type, sizeof type) && champ(rep, 2, apn, sizeof apn)
                  && strcmp(type, "IP") == 0 && m->cfg.apn && meme_debut(apn, m->cfg.apn);
    if (!apn_bon) {
        char cmd[80];
        commande(m, "AT+CFUN=0", 15000, NULL, NULL, 0);
        snprintf(cmd, sizeof cmd, "AT+CGDCONT=5,\"IP\",\"%s\"", m->cfg.apn ? m->cfg.apn : "");
        if (commande(m, cmd, 3000, NULL, NULL, 0) != ST87_OK) return ST87_ERREUR;
    } else {
        /* entre deux cycles, le module reste attaché et garde son adresse : pas de AT+CFUN (26 nov) */
        char etat[8], ip[48];
        commande(m, "AT+CEREG?", 3000, "+CEREG:", rep, sizeof rep);
        int attache = champ(rep, 1, etat, sizeof etat) && (atoi(etat) == 1 || atoi(etat) == 5);
        commande(m, "AT+CGPADDR=5", 3000, "+CGPADDR:", rep, sizeof rep);
        if (attache && champ(rep, 1, ip, sizeof ip) && ip[0]) {
            m->pret = 1;
            return ST87_OK;
        }
    }
    if (relancer_radio(m) != ST87_OK) return ST87_DELAI;
    m->pret = 1;
    return ST87_OK;
}

/* AT#RESET=1 (jamais 0), connexion de données, ping. */
static int remettre_a_zero(st87_t *m)
{
    m->cpt.remises_a_zero++;
    m->pile_bloquee = 0;
    m->broker_injoignable = 0;
    commande(m, "AT#RESET=1", 10000, NULL, NULL, 0);
    m->es.attendre_ms(m->cfg.attente_reset_ms);
    m->pret = 0;
    m->connecte = 0;
    m->socket = -1;
    if (st87_demarrer(m) != ST87_OK) return ST87_ERREUR;
    m->es.attendre_ms(m->cfg.attente_reseau_ms);
    return (reseau_ok(m) || retablir_reseau(m)) ? ST87_OK : ST87_ERREUR;
}

/* erreurs d'une pile MQTT bloquée (25 nov) : seule une remise à zéro la débloque */
static int erreur_de_pile(int code)
{
    return code == 2215 || code == 2218 || code == 2220 || code == 2226;
}

/* Après une ouverture ratée : ping ; sans réponse, relance de la radio ; sinon AT#RESET=1.
   Exception (10 déc) : Internet répond mais pas le broker (2152), et AT#RESET=1 n'y change rien. La
   première fois, on abandonne cette ouverture sans remise à zéro ; elle ne vient que si la suivante
   échoue de la même façon. */
static int reprendre(st87_t *m)
{
    m->cpt.reprises++;
    int internet = reseau_ok(m);
    if (!internet && retablir_reseau(m)) return ST87_OK;
    if (internet && !erreur_de_pile(m->erreur_connexion) && !m->broker_injoignable) {
        m->broker_injoignable = 1;
        return ST87_ERREUR;
    }
    return remettre_a_zero(m);
}

/* ------------------------------------------------------------------ MQTT */

static int connecter(st87_t *m)
{
    char cmd[ST87_LIGNE_MAX], rep[48], num[8];
    m->erreur_connexion = 0;
    snprintf(cmd, sizeof cmd, "AT#MQTTCFG=%s,60,60,3,%u", m->cfg.client, (unsigned)m->cfg.keepalive_s);
    if (commande(m, cmd, 5000, NULL, NULL, 0) != ST87_OK) {
        m->erreur_connexion = m->derniere_erreur;
        return ST87_ERREUR;
    }
    if (m->cfg.tls)   /* 7e : pas de #IPRECV ; 8e : profil de sécurité ; 9e : reprise de session */
        snprintf(cmd, sizeof cmd, "AT#SOCKETCREATE=5,0,TCP,,60,60,0,%u,1", (unsigned)m->cfg.profil_tls);
    else
        snprintf(cmd, sizeof cmd, "AT#SOCKETCREATE=5,0,TCP,,60,60");
    if (commande(m, cmd, 10000, "#SOCKETCREATE:", rep, sizeof rep) != ST87_OK || !champ(rep, 0, num, sizeof num)) {
        m->erreur_connexion = m->derniere_erreur;
        return ST87_ERREUR;
    }
    m->socket = atoi(num);
    snprintf(cmd, sizeof cmd, "AT#MQTTCONNECT=5,%d,%s,%u,%s,%s", m->socket, m->cfg.broker,
             (unsigned)m->cfg.port, m->cfg.utilisateur, m->cfg.mdp);
    int r = commande(m, cmd, 70000, NULL, NULL, 0);
    memset(cmd, 0, sizeof cmd);                   /* le mot de passe ne traîne pas en mémoire */
    if (r != ST87_OK) {
        m->erreur_connexion = m->derniere_erreur;   /* avant AT#SOCKETCLOSE, qui répond souvent 2104 */
        snprintf(cmd, sizeof cmd, "AT#SOCKETCLOSE=5,%d", m->socket);
        commande(m, cmd, 10000, NULL, NULL, 0);
        m->socket = -1;
        return ST87_ERREUR;
    }
    m->connecte = 1;
    /* abonnement aux topics exacts, en une commande ; 2216 possible si le broker répond en plus
       de 10 s : les messages retenus peuvent arriver quand même */
    size_t n = (size_t)snprintf(cmd, sizeof cmd, "AT#MQTTSUB=");
    int nb = 0;
    for (int i = 0; i < ST87_ABONNEMENTS_MAX && m->cfg.abonnements[i]; i++, nb++)
        n += (size_t)snprintf(cmd + n, sizeof cmd - n, "%s%s,1", nb ? "," : "", m->cfg.abonnements[i]);
    if (nb > 0) {
        r = commande(m, cmd, 30000, NULL, NULL, 0);
        if (r != ST87_OK && m->derniere_erreur != 2216) {
            m->erreur_connexion = m->derniere_erreur;
            return ST87_ERREUR;
        }
        attendre_ligne(m, NULL, m->cfg.attente_commandes_ms);   /* #MQTTRECV des commandes retenues */
    }
    return ST87_OK;
}

int st87_ouvrir_m(st87_t *m)
{
    if (m->connecte) return ST87_OK;
    m->nb_recus = 0;
    /* publication ratée à la connexion précédente (2215, 2218, #TCPSENDFAIL) : la pile MQTT est bloquée et
       seule une remise à zéro la débloque (25 nov). On la fait tout de suite, sans essai voué au 2220. */
    int r = m->pile_bloquee ? remettre_a_zero(m) : (!m->pret ? st87_demarrer(m) : ST87_OK);
    if (r != ST87_OK) {
        m->cpt.echecs++;
        return ST87_ERREUR;
    }
    for (uint8_t essai = 0; ; essai++) {
        if (connecter(m) == ST87_OK) {
            m->cpt.connexions++;
            m->broker_injoignable = 0;
            return ST87_OK;
        }
        m->connecte = 0;
        if (essai >= m->cfg.reprises || reprendre(m) != ST87_OK) {
            m->cpt.echecs++;
            return ST87_ERREUR;
        }
    }
}

int st87_publier_m(st87_t *m, const char *topic, const char *message)
{
    transmettre_recus(m);   /* l'envoi groupé est en connexion : une confirmation part dans celle-ci */
    if (!m->connecte) return ST87_ERREUR;
    if (!topic || !message || strlen(topic) > ST87_TOPIC_MAX || strlen(message) > ST87_MESSAGE_MAX
        || strchr(message, '"') || strchr(topic, ','))
        return ST87_REFUSE;
    char cmd[ST87_LIGNE_MAX];
    snprintf(cmd, sizeof cmd, "AT#MQTTPUB=%s,\"%s\",3,1,0", topic, message);
    int r = commande(m, cmd, 60000, NULL, NULL, 0);
    if (r != ST87_OK) {
        /* 2215 / 2218 / #TCPSENDFAIL : la connexion est perdue et la pile MQTT bloquée ; la prochaine
           ouverture commence par AT#RESET=1 */
        m->connecte = 0;
        m->pile_bloquee = 1;
        return ST87_ERREUR;
    }
    return ST87_OK;
}

void st87_fermer_m(st87_t *m, uint16_t nb_publies)
{
    (void)nb_publies;
    if (m->connecte && commande(m, "AT#MQTTDISC", 30000, NULL, NULL, 0) != ST87_OK)
        m->pret = 0;          /* pile peut-être bloquée : on revérifiera tout à la prochaine ouverture */
    m->connecte = 0;
    m->socket = -1;           /* AT#MQTTDISC ferme aussi la socket */
    transmettre_recus(m);     /* commandes reçues sans publication : confirmées à la connexion suivante */
}

/* ------------------------------------------------------------------ initialisation */

void st87_config_defaut(st87_config_t *c)
{
    memset(c, 0, sizeof *c);
    c->port = 8884;
    c->tls = 1;
    c->profil_tls = 2;
    c->client = "nilm_01";
    c->apn = "eapn1.net";
    c->abonnements[0] = "nilm/maison/cmd/plan";
    c->abonnements[1] = "nilm/maison/cmd/chauffe_eau";
    c->abonnements[2] = "nilm/maison/cmd/chauffage";
    c->keepalive_s = 120;
    c->attente_commandes_ms = 5000;
    c->attente_attache_ms = 180000;
    c->attente_reseau_ms = 30000;
    c->attente_reset_ms = 15000;
    c->relances_reseau = 2;
    c->attente_ping_s = 120;
    c->reprises = 2;
}

void st87_init(st87_t *m, const st87_es_t *es, const st87_config_t *cfg)
{
    memset(m, 0, sizeof *m);
    m->es = *es;
    m->cfg = *cfg;
    m->socket = -1;
    pilote = m;
}

const st87_compteurs_t *st87_compteurs(const st87_t *m) { return &m->cpt; }
size_t st87_taille(void) { return sizeof(st87_t); }

void st87_choisir(st87_t *m) { pilote = m; }
int  st87_ouvrir(void) { return pilote ? st87_ouvrir_m(pilote) : ST87_ERREUR; }
int  st87_publier(const char *topic, const char *message)
{
    return pilote ? st87_publier_m(pilote, topic, message) : ST87_ERREUR;
}
void st87_fermer(uint16_t nb_publies) { if (pilote) st87_fermer_m(pilote, nb_publies); }
