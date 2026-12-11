/* Identifiants du broker MQTT pour la carte (LIAISON_ST87M01 1).
 * Copier ce fichier en identifiants_broker.h, à côté de appli_nilm.c dans le projet CubeIDE, puis le remplir.
 * identifiants_broker.h est ignoré par Git (.gitignore) : ne jamais le pousser. Le pilote ne recopie jamais le
 * mot de passe dans son journal. */
#ifndef IDENTIFIANTS_BROKER_H
#define IDENTIFIANTS_BROKER_H

#define ST87_BROKER      "0.0.0.0"     /* adresse IP du broker (le module ne résout pas de nom sans AT#DNS) */
#define ST87_UTILISATEUR "a_remplir"   /* compte du module sur le broker, 25 caractères au plus */
#define ST87_MDP         "a_remplir"   /* 50 caractères au plus */

#error "identifiants_broker.h : remplir les trois valeurs ci-dessus, puis supprimer cette ligne"

#endif
