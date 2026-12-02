#!/bin/bash
# Ménage sécurité du VPS, étape 2 : à lancer SEULEMENT quand le module NB-IoT marche en TLS sur 8884.
# Azure > VM > Exécuter la commande > RunShellScript : coller tout le fichier.
# - remet le 1883 en local seulement (127.0.0.1 : garde l'EMS et les tests sur le serveur)
# - change le mot de passe du compte module_nbiot (à transmettre en direct à la personne B, jamais par écrit public)
# Après : Azure > Réseau > supprimer la règle entrante qui ouvrait le port 1883 pendant les tests.
set -e
CONF=/etc/mosquitto/conf.d/nilm.conf
cp $CONF $CONF.bak-$(date +%Y%m%d-%H%M)

if ! grep -q '^listener 8884' $CONF; then echo "STOP : pas de listener 8884, le module n'aurait plus d'acces."; exit 1; fi

sed -i 's/^listener 1883.*/listener 1883 127.0.0.1/' $CONF
echo "== 1883 limite a 127.0.0.1 =="

P=$(openssl rand -base64 18 | tr -d '/+=')
mosquitto_passwd -b /etc/mosquitto/passwd module_nbiot "$P"
chown mosquitto:mosquitto /etc/mosquitto/passwd; chmod 600 /etc/mosquitto/passwd
echo "== NOUVEAU MOT DE PASSE module_nbiot (a noter) : $P =="

systemctl restart mosquitto; sleep 2
echo "== MOSQUITTO =="; systemctl is-active mosquitto
echo "== PORTS (1883 doit etre sur 127.0.0.1 uniquement) =="; ss -ltn | grep -E ':(1883|8883|8884) '
