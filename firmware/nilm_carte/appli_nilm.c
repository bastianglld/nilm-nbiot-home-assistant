/* Application de la carte (partie C) – voir appli_nilm.h */
#include <stdio.h>
#include <string.h>
#include "main.h"
#include "appli_nilm.h"
#include "tic_decodeur.h"
#include "mesure_vi.h"
#include "nilm_flux.h"
#include "nilm_ia.h"
#include "pilotage.h"
#include "envoi_groupe.h"
#include "batterie_virtuelle.h"
#if LIAISON_ST87M01
#include "st87m01.h"
#include "identifiants_broker.h"   /* ST87_BROKER, ST87_UTILISATEUR, ST87_MDP : fichier local, jamais dans le dépôt */
#endif

/* ------------------------------------------------------------------ étalonnage de la mesure */
#define ADC_VOLTS_PAR_POINT  (1.8f / 4096.0f)  /* référence de l'ADC du STM32N6 : 1,8 V */
#define RAPPORT_CARTE        0.54f             /* ampli de la carte entre A0/A1 et PA8/PA9 (mesuré au GBF) */
#define V_CONNECTEUR         (ADC_VOLTS_PAR_POINT / RAPPORT_CARTE)   /* volts sur le connecteur par point ADC */
#define CORRECTION_V         1.0f              /* validé à l'oscilloscope le 6 novembre : pas de correction */
#define CORRECTION_I         1.0f

#if CAPTEURS_REELS
/* tension : adaptateur Mascot 8510 (230 V -> 9 V AC, 780 mA), pont R5 = 100 kΩ / R6 = 8,2 kΩ.
   Le secondaire donne plus que 9 V quand il ne débite presque rien : 10,7 V efficaces mesurés au multimètre
   le 25 novembre, secteur supposé à 230 V. À affiner avec le wattmètre de prise (tension secteur réelle). */
#define SECTEUR_V     230.0f
#define SECONDAIRE_V  10.7f
#define K_V  (V_CONNECTEUR * CORRECTION_V * (100.0f + 8.2f) / 8.2f * (SECTEUR_V / SECONDAIRE_V))
/* courant : pince SCT-013-000 (rapport 2000) sur R3 = 22 Ω, SPIRES tours de fil dans la pince */
#define SPIRES 1.0f
#define K_I  (V_CONNECTEUR * CORRECTION_I / 22.0f * 2000.0f / SPIRES)
#else
#define K_V  (V_CONNECTEUR * CORRECTION_V)
#define K_I  (V_CONNECTEUR * CORRECTION_I)
#endif

/* ------------------------------------------------------------------ état (lisible dans Live Expressions) */
tic_t tic;
mesure_vi_t mes;
nilm_flux_t nilm;
volatile int32_t nilm_etat_ia;           /* 0 = modèle prêt */
volatile uint32_t nb_octets_recus, nb_erreurs_uart;
volatile uint32_t nilm_messages, nilm_erreurs, nilm_duree_us, nilm_envois_rates;
volatile float cadence_hz;               /* échantillons par seconde : ~4000 */
volatile int32_t minute_vi;              /* minute courante en mode V/I */
static volatile uint8_t minute_vi_prete;
static uint32_t t_bloc;
pilotage_t pil;                          /* planning, ordres, état des relais (pilotage.h) */
volatile int32_t minute_actuelle = -1;   /* heure de la carte : TIC, ou mesure V/I, plus tard réseau NB-IoT */
static int32_t minute_pilotee = -1;
static char ligne_rx[96];                /* essais sur PC : lignes « MQTT <topic> <message> » reçues */
static uint8_t ligne_rx_n;
envoi_groupe_t envoi;                    /* file des messages MQTT, une connexion par heure par défaut (envoi_groupe.h) */

/* ------------------------------------------------------------------ envoi */
/* Un seul point de sortie : aujourd'hui le port du ST-LINK (PC), demain la liaison vers le ST87M01. */
static void envoyer_message(const char *ligne)
{
  if (HAL_UART_Transmit(&hcom_uart[COM1], (uint8_t *)ligne, (uint16_t)strlen(ligne), 100) != HAL_OK)
    nilm_envois_rates++;
}

/* Publication d'un message urgent (confirmation d'un relais) : connexion tout de suite, qui emporte aussi
   les mesures en attente. Les mesures de 15 minutes passent par envoi_mesure() (une connexion par heure par
   défaut, MESURES_PAR_CONNEXION) ; le niveau de la batterie par envoi_etat() (à chaque connexion). */
static void publier(const char *topic, const char *message)
{
  envoi_urgent(&envoi, topic, message);
}

/* ------------------------------------------------------------------ sorties relais
 * Deux voies de relais, câblées comme dans le document remis au technicien :
 *   D7 = PE11, étiquette CubeMX RELAIS_BAT -> relais 1 : coupe ou rétablit le +5 V USB de la batterie externe ;
 *   D8 = PD12, étiquette CubeMX RELAIS_CE  -> relais 2 : chauffe-eau (la LED rouge le montre aussi).
 * RELAIS_ACTIF_BAS dit à quel niveau le module colle :
 *   0 : Grove 2-Channel SPDT Relay (Seeed), commande par transistor : 3,3 V = relais collé (module utilisé) ;
 *   1 : module optocouplé à cavalier JD-VCC : 0 V = relais collé.
 * Dans CubeMX : GPIO_Output, contexte FSBL, niveau de départ = repos (Low si RELAIS_ACTIF_BAS vaut 0, High sinon).
 * Tant que ces étiquettes n'existent pas dans main.h, le code compile sans elles : seules la LED et les
 * lignes vers le PC montrent l'état. */
#ifndef RELAIS_ACTIF_BAS
#define RELAIS_ACTIF_BAS 0
#endif

static void sortie_relais(int voie, uint8_t colle)
{
#if defined(RELAIS_BAT_Pin) && defined(RELAIS_CE_Pin)
  GPIO_PinState niveau = (colle != 0) != (RELAIS_ACTIF_BAS != 0) ? GPIO_PIN_SET : GPIO_PIN_RESET;
  if (voie == 1) HAL_GPIO_WritePin(RELAIS_BAT_GPIO_Port, RELAIS_BAT_Pin, niveau);
  else           HAL_GPIO_WritePin(RELAIS_CE_GPIO_Port, RELAIS_CE_Pin, niveau);
#else
  (void)voie; (void)colle;
#endif
}

/* Relais d'un appareil flexible : seul le chauffe-eau a une sortie (D8) ; le radiateur n'a qu'une confirmation. */
static void commander_relais(int appareil, uint8_t etat)
{
  if (appareil == PILOTAGE_CHAUFFE_EAU)
  {
    if (etat) BSP_LED_On(LED_RED); else BSP_LED_Off(LED_RED);
    sortie_relais(2, etat);
  }
}

/* Batterie : le relais (D7) laisse passer le +5 V du chargeur seulement en mode « charge ».
   En « repos » et en « décharge », la batterie n'est pas rechargée. */
static void commander_batterie(uint8_t mode)
{
  sortie_relais(1, (uint8_t)(mode == 1));
}

/* ------------------------------------------------------------------ batterie virtuelle et jauge
 * La carte suit le niveau d'une batterie domestique simulée (mêmes paramètres que l'EMS : 5 kWh, 2,5 kW),
 * minute par minute, avec le mode décidé par le pilotage et la consommation mesurée de la maison.
 * Jauge de 5 LED, actives à l'état haut (LED + résistance 220 Ω vers GND) :
 *   D2 = PD0 (JAUGE1, la plus basse), D3 = PE9 (JAUGE2), D4 = PE0 (JAUGE3), D5 = PE10 (JAUGE4), D6 = PD5 (JAUGE5).
 * Dans CubeMX : GPIO_Output, contexte FSBL, niveau de départ Low, étiquettes JAUGE1 à JAUGE5. */
static batterie_virtuelle_t bv;
static float conso_minute_w;              /* puissance de la maison sur la dernière minute (TIC ou mesure) */
static int jauge_affichee = -1;

static void afficher_jauge(int n)
{
#if defined(JAUGE1_Pin) && defined(JAUGE2_Pin) && defined(JAUGE3_Pin) && defined(JAUGE4_Pin) && defined(JAUGE5_Pin)
  GPIO_TypeDef *const ports[5] = { JAUGE1_GPIO_Port, JAUGE2_GPIO_Port, JAUGE3_GPIO_Port, JAUGE4_GPIO_Port,
                                   JAUGE5_GPIO_Port };
  const uint16_t broches[5] = { JAUGE1_Pin, JAUGE2_Pin, JAUGE3_Pin, JAUGE4_Pin, JAUGE5_Pin };
  for (int i = 0; i < 5; i++) HAL_GPIO_WritePin(ports[i], broches[i], i < n ? GPIO_PIN_SET : GPIO_PIN_RESET);
#else
  (void)n;
#endif
}

/* Décide l'état des appareils pour la minute actuelle ; commande et confirme ce qui a changé. */
static void piloter(void)
{
  if (minute_actuelle < 0) return;
  /* confirmations de la minute retenues : une seule connexion, à la fin (10 déc : deux relais changés au
     démarrage ouvraient deux connexions, et la ligne RELAIS affichée après la 1re était périmée) */
  envoi_retenir(&envoi);
  uint8_t batterie_avant = pil.batterie;
  int premiere = (pil.minute < 0);
  uint32_t change = pilotage_evaluer(&pil, minute_actuelle);
  minute_pilotee = minute_actuelle;
  int hh = (int)((minute_actuelle % 1440) / 60), mm = (int)(minute_actuelle % 60);
  {
    /* niveau de la batterie, « hhmm;NN;M » (heure, %, mode 0 repos / 1 charge / 2 décharge) : gardé à jour chaque
       minute, publié sur nilm/maison/batterie à la prochaine connexion (sans en ouvrir une) */
    char etat[48];                         /* 9 ou 10 caractères ; marge pour l'avertissement de troncature de gcc */
    snprintf(etat, sizeof etat, "%02d%02d;%02d;%u", hh, mm, bv_pourcent(&bv), (unsigned)(pil.batterie % 3));
    envoi_etat(&envoi, "nilm/maison/batterie", etat);
  }
  for (int a = 0; a < PILOTAGE_NB_APPAREILS; a++)
  {
    if (!(change & (1u << a))) continue;
    commander_relais(a, pil.app[a].etat);
    char topic[48], msg[8], info[64];
    if (pilotage_confirmation(&pil, a, topic, sizeof topic, msg, sizeof msg) == 0) publier(topic, msg);
    snprintf(info, sizeof info, "RELAIS %02d%02d %s %s (%s)\r\n", hh, mm, pilotage_nom(a), msg,
             pilotage_nom_origine(pil.app[a].origine));
    envoyer_message(info);
  }
  if (premiere || pil.batterie != batterie_avant)
  {
    static const char *const MODES[] = { "repos", "charge", "decharge" };
    char info[48];
    commander_batterie(pil.batterie);
    snprintf(info, sizeof info, "BATTERIE %02d%02d %s\r\n", hh, mm, MODES[pil.batterie % 3]);
    envoyer_message(info);
  }
  bv_minute(&bv, pil.batterie, conso_minute_w);   /* une minute de batterie virtuelle */
  int n = bv_niveau(&bv, 5);
  if (n != jauge_affichee)
  {
    char info[48];
    jauge_affichee = n;
    afficher_jauge(n);
    snprintf(info, sizeof info, "JAUGE %02d%02d %d %% (%d/5)\r\n", hh, mm, bv_pourcent(&bv), n);
    envoyer_message(info);
  }
  envoi_relacher(&envoi);                 /* connexion maintenant si une confirmation l'a demandée */
}

/* Message MQTT reçu sur nilm/maison/cmd/+ : planning de l'EMS ou ordre de Home Assistant.
   Point d'entrée pour le pilote du ST87M01 (partie B) ; sur PC, lignes « MQTT <topic> <message> ». */
void appli_message_recu(const char *topic, const char *message)
{
  int r = pilotage_message(&pil, topic, message, minute_actuelle);
  char info[64];
  static const char *const RES[] = { "ignore", "planning ok", "ordre ok", "ordre deja recu" };
  snprintf(info, sizeof info, "RECU %s : %s\r\n", topic, r < 0 ? "REJETE" : RES[r]);
  envoyer_message(info);
  if (r == PILOTAGE_RECU_PLAN || r == PILOTAGE_RECU_ORDRE) piloter();
}

/* ------------------------------------------------------------------ COM1 (TIC) reçu par interruption
 * Les octets du port du ST-LINK (USART1) arrivent dans un tampon circulaire, vidé par appli_pas(). Avant, la
 * TIC était lue en scrutation : pendant une connexion du module (≈ 17 s, essai du 10 décembre), les trames
 * étaient perdues. Une trame fait ~340 octets : 64 ko couvrent ~3 min, assez pour une connexion
 * (MODULE_BUDGET_MS + 30 s). Après une connexion, la carte rattrape son retard avant d'en ouvrir une autre
 * (COM1_RETARD_MAX) : deux connexions ratées de suite avaient fait déborder le tampon (10 déc). */
#define COM1_TAMPON 65536u                        /* puissance de 2 ; ~3 min de trames TIC */
static uint8_t com1_tampon[COM1_TAMPON];
static volatile uint32_t com1_ecrit, com1_lu;
volatile uint32_t nb_octets_perdus;               /* tampon plein (connexion très longue) */
#define COM1_RETARD_MAX 1024u                     /* ~3 trames en attente : au-delà, pas de nouvelle connexion */

void appli_octet_com1(uint8_t c)
{
  if (com1_ecrit - com1_lu < COM1_TAMPON) com1_tampon[com1_ecrit++ % COM1_TAMPON] = c;
  else nb_octets_perdus++;
}

void USART1_IRQHandler(void)                      /* COM1 = USART1 (COM1_UART du BSP) */
{
  USART_TypeDef *u = hcom_uart[COM1].Instance;
  while (u->ISR & USART_ISR_RXNE_RXFNE) appli_octet_com1((uint8_t)u->RDR);
  if (u->ISR & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE | USART_ISR_PE))
  {
    u->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF;
    nb_erreurs_uart++;
  }
}

static void com1_reception_demarrer(void)
{
  USART_TypeDef *u = hcom_uart[COM1].Instance;
  u->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF;
  SET_BIT(u->CR1, USART_CR1_RXNEIE_RXFNEIE);
  HAL_NVIC_SetPriority(USART1_IRQn, 5, 0);
  HAL_NVIC_EnableIRQ(USART1_IRQn);
}

static int com1_lire(uint8_t *c)
{
  if (com1_lu == com1_ecrit) return 0;
  *c = com1_tampon[com1_lu % COM1_TAMPON];
  com1_lu++;
  return 1;
}

/* Essais sur PC : une ligne de texte hors trame TIC (« MQTT nilm/maison/cmd/plan 2101;R;... ») */
static void octet_ligne(uint8_t c)
{
  c &= 0x7F;
  if (c == '\r' || c == '\n' || c == 0x02 || c == 0x03)
  {
    ligne_rx[ligne_rx_n] = 0;
    if (ligne_rx_n > 5 && strncmp(ligne_rx, "MQTT ", 5) == 0)
    {
      char *topic = ligne_rx + 5, *msg = strchr(topic, ' ');
      if (msg) { *msg++ = 0; appli_message_recu(topic, msg); }
    }
    ligne_rx_n = 0;
    return;
  }
  if (ligne_rx_n < sizeof ligne_rx - 1) ligne_rx[ligne_rx_n++] = (char)c;
}

/* Une puissance datée -> NILM ; si une fenêtre est prête, le modèle tourne et le message part. */
static void puissance_vers_nilm(int32_t minute, float puissance)
{
  conso_minute_w = puissance;
  if (!nilm_flux_mesure(&nilm, minute, puissance)) return;
  if (nilm_etat_ia != 0)
  {
    char err[48];                                 /* modèle pas prêt : on le signale au lieu de se taire */
    snprintf(err, sizeof err, "NILM ERREUR init=%ld\r\n", (long)nilm_etat_ia);
    envoyer_message(err);
    return;
  }
  uint32_t duree;
  int err = nilm_ia_calculer(&nilm, &duree);
  if (err != 0)
  {
    nilm_erreurs++;
    char l[64];
    snprintf(l, sizeof l, "NILM ERREUR calcul=%d (npu bloque si -10)\r\n", err);
    envoyer_message(l);
    return;
  }
  nilm_duree_us = duree;
  nilm_messages++;
  char ligne[80];
#if NILM_AFFICHER_DUREE                           /* durée du calcul en fin de ligne, pour les essais */
  snprintf(ligne, sizeof ligne, "NILM %s t=%luus\r\n", nilm.message, (unsigned long)duree);
#else
  snprintf(ligne, sizeof ligne, "NILM %s\r\n", nilm.message);
#endif
  envoyer_message(ligne);
  envoi_mesure(&envoi, "nilm/maison/etat", nilm.message);   /* en file : connexion toutes les 4 mesures */
  BSP_LED_Toggle(LED_BLUE);
}

/* ------------------------------------------------------------------ liaison MQTT (envoi groupé)
 * Les trois fonctions appelées par envoi_groupe : des lignes vers le PC (LIAISON_ST87M01 0, essais sur PC),
 * ou le pilote du ST87M01 (LIAISON_ST87M01 1 : connexion TLS + MQTT, AT#MQTTPUB, déconnexion). Chacune
 * renvoie 0 si tout s'est bien passé. */
#if !LIAISON_ST87M01
static int liaison_ouvrir(void)
{
  envoyer_message("CONNEXION ouverte\r\n");
  return 0;
}

static int liaison_publier(const char *topic, const char *message)
{
  char ligne[96];
  uint32_t rates = nilm_envois_rates;               /* envoyer_message compte les envois ratés */
  snprintf(ligne, sizeof ligne, "MQTT %s %s\r\n", topic, message);
  envoyer_message(ligne);
  return nilm_envois_rates == rates ? 0 : -1;
}

static void liaison_fermer(uint16_t nb_publies)
{
  char ligne[48];
  snprintf(ligne, sizeof ligne, "CONNEXION fermee (%u messages)\r\n", (unsigned)nb_publies);
  envoyer_message(ligne);
}

static const envoi_liaison_t LIAISON = { liaison_ouvrir, liaison_publier, liaison_fermer };
#else
/* Module ST87M01 (pilote de la partie B, st87m01.c) sur USART3 : PD9 = D0 (RX), PD8 = D1 (TX), 115 200 bauds
 * 8N1 (CubeMX, contexte FSBL). Écriture en scrutation, réception par interruption. */
extern UART_HandleTypeDef huart3;
static st87_t module;

/* Réception du module par interruption (USART3) dans un tampon circulaire, comme la TIC : en scrutation, des
   caractères se perdaient quand le module parlait pendant que la carte envoyait une commande (« ROR: 2153 »,
   essai du 10 décembre). */
#define MODULE_TAMPON 2048u
static uint8_t module_tampon[MODULE_TAMPON];
static volatile uint32_t module_ecrit, module_lu;

void USART3_IRQHandler(void)
{
  USART_TypeDef *u = huart3.Instance;
  while (u->ISR & USART_ISR_RXNE_RXFNE)
  {
    uint8_t c = (uint8_t)u->RDR;
    if (module_ecrit - module_lu < MODULE_TAMPON) module_tampon[module_ecrit++ % MODULE_TAMPON] = c;
  }
  if (u->ISR & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE | USART_ISR_PE))
    u->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF;
}

static void module_reception_demarrer(void)
{
  USART_TypeDef *u = huart3.Instance;
  u->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF;
  SET_BIT(u->CR1, USART_CR1_RXNEIE_RXFNEIE);
  HAL_NVIC_SetPriority(USART3_IRQn, 4, 0);
  HAL_NVIC_EnableIRQ(USART3_IRQn);
}

static int module_octet(uint8_t *c)
{
  if (module_lu == module_ecrit) return 0;
  *c = module_tampon[module_lu % MODULE_TAMPON];
  module_lu++;
  return 1;
}

/* Durée maximale d'une connexion (MODULE_BUDGET_MS) : au-delà, les commandes échouent tout de suite. Sans
   cette limite, une reprise a bloqué la carte ~10 min le 10 décembre (pings de 120 s, relances radio). */
static uint32_t module_echeance;                  /* 0 : pas de limite en cours */

static uint32_t module_borner(uint32_t ms)
{
  if (module_echeance == 0) return ms;
  int32_t reste = (int32_t)(module_echeance - HAL_GetTick());
  if (reste <= 0) return 0;
  return ms < (uint32_t)reste ? ms : (uint32_t)reste;
}

static int module_ecrire(const char *t)
{
  if (module_echeance && module_borner(1) == 0) return -1;
  return HAL_UART_Transmit(&huart3, (uint8_t *)t, (uint16_t)strlen(t), 1000) == HAL_OK ? 0 : -1;
}

/* Une ligne du module, sans \r\n : 1 si une ligne est lue, 0 si le délai est écoulé. */
static int module_lire_ligne(char *l, size_t taille, uint32_t delai_ms)
{
  size_t n = 0;
  uint32_t t0 = HAL_GetTick();
  delai_ms = module_borner(delai_ms);
  for (;;)
  {
    uint8_t c;
    if (module_octet(&c))
    {
      if (c == '\n') { l[n] = 0; return 1; }
      if (c != '\r' && n < taille - 1) l[n++] = (char)c;
    }
    else if (HAL_GetTick() - t0 >= delai_ms) return 0;
  }
}

static uint32_t module_maintenant(void) { return HAL_GetTick(); }
static void module_attendre(uint32_t ms) { HAL_Delay(module_borner(ms)); }

#if JOURNAL_ST87M01
/* Échanges AT gardés en mémoire pendant la connexion, puis écrits sur COM1 par journal_vider() : écrire
   directement à 9 600 bauds bloquerait la carte ~50 ms par ligne, et les réponses du module (115 200 bauds)
   seraient perdues pendant ce temps (essai du 10 décembre : OK de AT#SOCKETCREATE perdu). */
static char journal[8192];
static size_t journal_n;

static void module_journal(const char *texte)
{
  size_t reste = sizeof journal - journal_n;
  if (reste <= 1) return;
  int n = snprintf(journal + journal_n, reste, "ST87 %.80s\r\n", texte);
  if (n > 0) journal_n += ((size_t)n < reste) ? (size_t)n : reste - 1;
}

static void journal_vider(void)
{
  if (journal_n == 0) return;
  HAL_UART_Transmit(&hcom_uart[COM1], (uint8_t *)journal, (uint16_t)journal_n, (uint32_t)(2 * journal_n + 100));
  journal_n = 0;
}
#define MODULE_JOURNAL module_journal
#else
static void journal_vider(void) {}
#define MODULE_JOURNAL NULL
#endif

/* Début et fin de chaque connexion de l'envoi groupé, écrits sur COM1 hors des échanges avec le module. */
static uint32_t module_debut;

static uint8_t module_publication_ratee;
static uint32_t perdus_signales;

static void module_fin(const char *etat)
{
  char l[112];
  snprintf(l, sizeof l, "ST87 connexion %s en %lu ms\r\n", etat, (unsigned long)(HAL_GetTick() - module_debut));
  module_echeance = 0;
  journal_vider();
  envoyer_message(l);
  uint32_t perdus = nb_octets_perdus;
  if (perdus != perdus_signales)          /* tampon de la TIC plein pendant la connexion */
  {
    snprintf(l, sizeof l, "TIC %lu octets perdus (tampon plein)\r\n", (unsigned long)(perdus - perdus_signales));
    perdus_signales = perdus;
    envoyer_message(l);
  }
}

static int module_ouvrir(void)
{
  envoyer_message("ST87 connexion...\r\n");
  module_publication_ratee = 0;
  module_debut = HAL_GetTick();
  module_echeance = module_debut + MODULE_BUDGET_MS;
  if (module_echeance == 0) module_echeance = 1;
  int r = st87_ouvrir();
  if (r != 0) module_fin(module_borner(1) ? "ratee" : "abandonnee (duree max)");
  return r;
}

static void module_fermer(uint16_t nb_publies)
{
  module_echeance = HAL_GetTick() + 30000;        /* le temps de AT#MQTTDISC, même après la limite */
  if (module_echeance == 0) module_echeance = 1;
  st87_fermer(nb_publies);
  char etat[64];
  if (module_publication_ratee)            /* la file reste pour la connexion suivante */
    snprintf(etat, sizeof etat, "publication en echec (%u publies, %u en attente)", (unsigned)nb_publies,
             (unsigned)(envoi.nb + envoi.etat_a_publier));
  else
    snprintf(etat, sizeof etat, "ok (%u messages)", (unsigned)nb_publies);
  module_fin(etat);
}

static int module_publier(const char *topic, const char *message)
{
  int r = st87_publier(topic, message);
  if (r != 0) module_publication_ratee = 1;
  return r;
}

#if ESSAI_ST87M01 >= 1
/* Lit tout ce que le module envoie pendant duree_ms ; les fins de ligne deviennent « | ». */
static size_t module_lire_tout(char *rep, size_t taille, uint32_t duree_ms)
{
  size_t n = 0;
  uint32_t t0 = HAL_GetTick();
  while (HAL_GetTick() - t0 < duree_ms)
  {
    uint8_t c;
    if (module_octet(&c) && n < taille - 1)
    {
      if (c >= ' ') rep[n++] = (char)c;
      else if (c == '\n' && n > 0 && rep[n - 1] != '|') rep[n++] = '|';
    }
  }
  rep[n] = 0;
  return n;
}

/* Un essai : réveil éventuel (envoyé, puis réponse jetée), commande, réponse sur COM1. */
static void essai_une(const char *nom, const char *reveil, const char *cmd)
{
  char rep[64], ligne[96];
  if (reveil) { module_ecrire(reveil); module_lire_tout(rep, sizeof rep, 200); }
  module_ecrire(cmd);
  size_t n = module_lire_tout(rep, sizeof rep, 1000);
  snprintf(ligne, sizeof ligne, "ESSAI %s : %s\r\n", nom, n ? rep : "(rien)");
  envoyer_message(ligne);
}

/* Essai 1 : le module répond-il (fils D0/D1, interrupteur SW300, cavalier J201), et que reçoit-il ? A : AT seul ;
   B : deux AT collés ; C à E : un \r de réveil, 200 ms, puis la commande. Si A échoue et B/C passent, le module
   perd le 1er caractère au réveil. */
static void essai_at(void)
{
  char rep[64];
  module_lire_tout(rep, sizeof rep, 300);           /* vide ce que le module a envoyé avant */
  essai_une("A", NULL, "AT\r");
  essai_une("B", NULL, "AT\rAT\r");
  essai_une("C", "\r", "AT\r");
  essai_une("D", "\r", "ATI\r");
  essai_une("E", "\r", "AT#SLEEPMODE?\r");
}
#endif

#if ESSAI_ST87M01 >= 2
/* Essai 2 : un cycle complet comme en fonctionnement normal, sur un topic autorisé par l'ACL du broker. */
static void essai_tls(void)
{
  char ligne[64];
  uint32_t t0 = HAL_GetTick();
  envoyer_message("ESSAI TLS : connexion...\r\n");
  int r = st87_ouvrir();
  if (r == 0)
  {
    r = st87_publier("nilm/maison/dispo", "online");
    st87_fermer(r == 0 ? 1 : 0);
  }
  journal_vider();
  snprintf(ligne, sizeof ligne, "ESSAI TLS : %s en %lu ms\r\n", r == 0 ? "ok" : "echec",
           (unsigned long)(HAL_GetTick() - t0));
  envoyer_message(ligne);
}
#endif
#endif /* LIAISON_ST87M01 */

/* ------------------------------------------------------------------ interface */
void appli_init(void)
{
#if LIAISON_ST87M01
  {
    static const envoi_liaison_t liaison_module = { module_ouvrir, module_publier, module_fermer };
    st87_config_t cfg;
    st87_config_defaut(&cfg);               /* 8884, TLS profil 2, topics plan / chauffe_eau / chauffage */
    cfg.broker = ST87_BROKER;
    cfg.utilisateur = ST87_UTILISATEUR;
    cfg.mdp = ST87_MDP;
    cfg.reprises = 1;                       /* une reprise au plus par connexion (2 par défaut) */
    cfg.relances_reseau = 1;                /* une relance de la radio au plus (2) */
    cfg.attente_attache_ms = 60000;         /* l'attache continue dans le module au-delà (180 s) */
    cfg.attente_reseau_ms = 10000;          /* (30 s) */
    cfg.attente_ping_s = 20;                /* (120 s) */
    const st87_es_t es = { module_ecrire, module_lire_ligne, module_maintenant, module_attendre,
                           appli_message_recu, MODULE_JOURNAL };
    st87_init(&module, &es, &cfg);
    envoi_init(&envoi, &liaison_module);
  }
#else
  envoi_init(&envoi, &LIAISON);
#endif
  envoi_cadence(&envoi, MESURES_PAR_CONNEXION);
  tic_init(&tic);
  mesure_init(&mes, 4000, K_V, K_I, 60);
  nilm_flux_init(&nilm);
  pilotage_init(&pil);
  bv_init(&bv);
  afficher_jauge(0);                       /* jauge éteinte tant que l'heure n'est pas connue */
  sortie_relais(1, 0);                     /* relais au repos tant que l'heure n'est pas connue */
  sortie_relais(2, 0);
  envoyer_message("DEMARRAGE : init du modele...\r\n");
  nilm_etat_ia = nilm_ia_init();
  {
    char l[48];
    snprintf(l, sizeof l, "DEMARRAGE : modele etat %ld\r\n", (long)nilm_etat_ia);
    envoyer_message(l);
  }
  minute_vi = nilm_minute_horodate(DEPART_HORODATE);
  com1_reception_demarrer();               /* TIC par interruption (USART1) */
#if LIAISON_ST87M01
  module_reception_demarrer();             /* module par interruption (USART3) */
#endif
#if LIAISON_ST87M01 && ESSAI_ST87M01 >= 1
  essai_at();
#endif
#if LIAISON_ST87M01 && ESSAI_ST87M01 >= 2
  essai_tls();
#endif
}

/* Interruption de l'ADC : un couple (tension, courant) toutes les 250 µs. */
void appli_echantillon(uint16_t v_brut, uint16_t i_brut)
{
  int r = mesure_echantillon(&mes, v_brut, i_brut);
  if (r == MESURE_RIEN) return;
  uint32_t t = HAL_GetTick();                     /* un bloc = 4000 échantillons = 1 s */
  if (t_bloc != 0 && t != t_bloc) cadence_hz = 4000000.0f / (float)(t - t_bloc);
  t_bloc = t;
  if (r == MESURE_MINUTE) minute_vi_prete = 1;    /* traité dans la boucle, hors interruption */
}

static void trame_tic_valide(void)
{
  BSP_LED_Toggle(LED_GREEN);
  int32_t minute = nilm_minute_horodate(tic.horodate);
  if (minute >= 0) minute_actuelle = minute;
#if SOURCE_PUISSANCE == SOURCE_TIC
  puissance_vers_nilm(minute, (float)tic.papp_va);
#else
  if (minute >= 0) minute_vi = minute;            /* une trame TIC remet l'horloge à l'heure */
#endif
}

void appli_pas(void)
{
#if LIAISON_ST87M01
  journal_vider();                         /* échanges AT de la dernière connexion */
#endif
  /* En retard sur la TIC (après une longue connexion) : les messages attendent en file que la carte ait
     rattrapé, puis partent dans une seule connexion. */
  static uint8_t retard_tic;
  if (!retard_tic && com1_ecrit - com1_lu > COM1_RETARD_MAX)
  {
    retard_tic = 1;
    envoi_retenir(&envoi);
  }
  uint8_t octet;
  for (int n = 0; n < 32 && com1_lire(&octet); n++)   /* 32 octets au plus par pas : piloter() suit */
  {
    nb_octets_recus++;
    if (tic_octet(&tic, octet) == TIC_TRAME_OK) trame_tic_valide();
    octet_ligne(octet);
  }

#if SOURCE_PUISSANCE == SOURCE_VI
  if (minute_vi_prete)
  {
    minute_vi_prete = 0;
    int32_t m = minute_vi++;                      /* minute qui vient de se terminer */
    minute_actuelle = minute_vi;
    float s = mes.s_minute, p = mes.p_minute;
    /* une ligne par minute pour l'étalonnage : U (dV), I (cA), P (W), S (VA), fp (centièmes) */
    char ligne[96];
#if CAPTEURS_REELS
    snprintf(ligne, sizeof ligne, "VI %02ld%02ld U=%ld dV I=%ld cA P=%ld W S=%ld VA fp=%ld\r\n",
             (long)((m % 1440) / 60), (long)(m % 60), (long)(mes.vrms * 10.0f), (long)(mes.irms * 100.0f),
             (long)p, (long)s, (long)(mes.fp * 100.0f));
#else
    /* essai au générateur : valeurs efficaces en millivolts sur le connecteur (A1 tension, A0 courant) */
    (void)p;
    snprintf(ligne, sizeof ligne, "VI %02ld%02ld U=%ld mV I=%ld mV fp=%ld (centiemes)\r\n",
             (long)((m % 1440) / 60), (long)(m % 60), (long)(mes.vrms * 1000.0f), (long)(mes.irms * 1000.0f),
             (long)(mes.fp * 100.0f));
#endif
    envoyer_message(ligne);
    puissance_vers_nilm(m, s);
  }
#endif

  if (minute_actuelle >= 0 && minute_actuelle != minute_pilotee) piloter();   /* une fois par minute */

  if (retard_tic && com1_ecrit - com1_lu <= COM1_RETARD_MAX)
  {
    retard_tic = 0;
    envoi_relacher(&envoi);                /* retard rattrapé : connexion si un message l'a demandée */
  }
}
