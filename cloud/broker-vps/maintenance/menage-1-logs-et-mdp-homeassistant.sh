#!/bin/bash
# Ménage sécurité du VPS, étape 1 (sans risque pour le module NB-IoT).
# Azure > VM > Exécuter la commande > RunShellScript : coller tout le fichier.
# - retire "log_type all" (journal trop bavard, ajouté pour les tests)
# - change le mot de passe du compte homeassistant (à faire dès qu'un mot de passe a pu être vu)
# - affiche l'état des ports 1883 / 8883 / 8884
# Après : reporter le nouveau mot de passe dans /share/mosquitto/pont-vps.conf (Home Assistant, add-on Terminal & SSH : nano) et redémarrer l'add-on Mosquitto.
set -e
CONF=/etc/mosquitto/conf.d/nilm.conf
cp $CONF $CONF.bak-$(date +%Y%m%d-%H%M)

sed -i '/^log_type all/d' $CONF
echo "== log_type all retire =="

P=$(openssl rand -base64 18 | tr -d '/+=')
mosquitto_passwd -b /etc/mosquitto/passwd homeassistant "$P"
chown mosquitto:mosquitto /etc/mosquitto/passwd; chmod 600 /etc/mosquitto/passwd
echo "== NOUVEAU MOT DE PASSE homeassistant (a noter) : $P =="

systemctl restart mosquitto; sleep 2
echo "== MOSQUITTO =="; systemctl is-active mosquitto
echo "== PORTS OUVERTS =="; ss -ltn | grep -E ':(1883|8883|8884) '
echo "== LISTENERS DANS LA CONF =="; grep -n '^listener' $CONF
echo "== 8884 (TLS module) =="; [ -f /etc/mosquitto/certs-module/ca.crt ] && echo "CA privee presente" || echo "8884 PAS ENCORE INSTALLE (lancer ca-module-8884.sh)"
echo "== DERNIERES CONNEXIONS DU MODULE =="; journalctl -u mosquitto --since "7 days ago" --no-pager | grep -E "nilm_01|module_nbiot" | tail -5 || true
