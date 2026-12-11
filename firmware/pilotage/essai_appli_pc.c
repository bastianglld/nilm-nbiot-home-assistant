/*
 * Essai de l'application complète de la carte sur PC, sans la carte (partie C, pilotage).
 * Le flux envoyé par simulateur_tic.py (--sortie, trames TIC et lignes « MQTT … ») est donné octet par octet comme
 * par l'interruption de l'UART (appli_octet_com1) ; ce que la carte enverrait au PC est écrit sur la sortie
 * standard. Compilé avec LIAISON_ST87M01=0 : les messages MQTT sortent en lignes « MQTT … ». Le modèle NILM est remplacé
 * par un calcul vide (les messages NILM ont tous des appareils à 0) : seul le pilotage est vérifié ici.
 *
 *   gcc -std=c11 -DLIAISON_ST87M01=0 -Iessai_pc -I. -I../nilm_carte -I../tic -I../mesure_vi essai_appli_pc.c pilotage.c ../nilm_carte/appli_nilm.c \
 *       ../nilm_carte/nilm_flux.c ../nilm_carte/envoi_groupe.c ../tic/tic_decodeur.c ../mesure_vi/mesure_vi.c -lm -o essai
 *   ./essai flux.bin [rafale]
 * rafale (1 par défaut) : octets donnés d'un coup, comme après une longue connexion du module, puis assez de pas
 * pour les traiter (32 octets par pas).
 */
#include <stdio.h>
#include <stdlib.h>
#include "main.h"
#include "appli_nilm.h"
#include "nilm_ia.h"

static USART_TypeDef usart1;
UART_HandleTypeDef hcom_uart[1] = { { &usart1, 0, 0 } };
static FILE *flux;

void HAL_NVIC_SetPriority(IRQn_Type irq, uint32_t p, uint32_t s) { (void)irq; (void)p; (void)s; }
void HAL_NVIC_EnableIRQ(IRQn_Type irq) { (void)irq; }
void HAL_Delay(uint32_t ms) { (void)ms; }

HAL_StatusTypeDef HAL_UART_Transmit(UART_HandleTypeDef *h, const uint8_t *o, uint16_t n, uint32_t t)
{
    (void)h; (void)t;
    fwrite(o, 1, n, stdout);
    return HAL_OK;
}

GPIO_TypeDef essai_port_bat = { "RELAIS_BAT" }, essai_port_ce = { "RELAIS_CE" };
GPIO_TypeDef essai_port_j1 = { "JAUGE1" }, essai_port_j2 = { "JAUGE2" }, essai_port_j3 = { "JAUGE3" },
             essai_port_j4 = { "JAUGE4" }, essai_port_j5 = { "JAUGE5" };
void HAL_GPIO_WritePin(GPIO_TypeDef *port, uint16_t pin, GPIO_PinState etat)
{
    (void)pin;
    printf("GPIO %s %d\r\n", port->nom, (int)etat);
}

void BSP_LED_On(int l) { (void)l; }
void BSP_LED_Off(int l) { (void)l; }
void BSP_LED_Toggle(int l) { (void)l; }
uint32_t HAL_GetTick(void) { return 0; }

int nilm_ia_init(void) { return 0; }
int nilm_ia_calculer(nilm_flux_t *f, uint32_t *duree_us)
{
    static float zero[NILM_NB_SORTIES * NILM_FENETRE];
    nilm_flux_resultat(f, zero, 0);
    if (duree_us) *duree_us = 0;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2 || !(flux = fopen(argv[1], "rb"))) { fprintf(stderr, "usage : %s flux.bin [rafale]\n", argv[0]); return 1; }
    long rafale = argc > 2 ? atol(argv[2]) : 1;
    if (rafale < 1) rafale = 1;
    appli_init();
    int c, fini = 0;
    while (fini < 3)                     /* par défaut un octet par pas, comme la scrutation d'avant */
    {
        for (long k = 0; k < rafale; k++)
        {
            if ((c = fgetc(flux)) == EOF) { fini++; break; }
            appli_octet_com1((uint8_t)c);
        }
        for (long k = 0; k < rafale / 32 + 1; k++) appli_pas();
    }
    return 0;
}
