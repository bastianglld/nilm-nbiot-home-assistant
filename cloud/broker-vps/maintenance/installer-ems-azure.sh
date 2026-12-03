#!/bin/bash
# Installe ou met à jour l'EMS (flexibilite/) sur le VPS Azure, sans SSH ni scp.
# Portail Azure > VM > Exécuter la commande > RunShellScript : coller tout le fichier.
# Utilisé le 12/11/2026 pour la première installation (le dossier était alors embarqué dans le script ;
# cette version le télécharge depuis la branche main du dépôt, qui est public).
# - ajoute le compte broker « ems » (sans toucher aux autres comptes ni à nilm.conf), mot de passe aléatoire
# - recharge Mosquitto (reload : les connexions en cours ne sont pas coupées)
# - installe l'EMS avec flexibilite/deploiement/installer-ems.sh (/opt/ems, services systemd) avec Tempo pour le planning et Base comme offre actuelle
# Relançable sans risque : ce qui existe déjà est gardé.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive

echo "== 1. Compte ems dans Mosquitto"
if grep -q '^user ems$' /etc/mosquitto/acl; then
  echo "   déjà dans l'ACL"
else
  cp /etc/mosquitto/acl /etc/mosquitto/acl.avant-ems
  cat >> /etc/mosquitto/acl <<'ACL'

# EMS (flexibilite/ems_serveur.py) : lit les mesures, publie le planning et les conseils
user ems
topic read nilm/maison/etat
topic write nilm/maison/cmd/plan
topic write nilm/maison/conseils
ACL
fi
MDP_EMS=""
if [ -f /etc/ems/ems.env ]; then
  echo "   /etc/ems/ems.env existe déjà : mot de passe gardé"
elif grep -q '^ems:' /etc/mosquitto/passwd; then
  echo "   ERREUR : compte ems déjà dans passwd mais pas de /etc/ems/ems.env. Le supprimer : mosquitto_passwd -D /etc/mosquitto/passwd ems"; exit 1
else
  cp /etc/mosquitto/passwd /etc/mosquitto/passwd.avant-ems
  MDP_EMS=$(openssl rand -base64 18 | tr -d '/+=')
  mosquitto_passwd -b /etc/mosquitto/passwd ems "$MDP_EMS"
  install -d -m 750 /etc/ems
  umask 077
  printf 'MQTT_PASSWORD=%s\nEMS_OFFRE=Tempo\nEMS_OFFRE_ACTUELLE=Base\n' "$MDP_EMS" > /etc/ems/ems.env
  umask 022
fi
chown mosquitto:mosquitto /etc/mosquitto/passwd /etc/mosquitto/acl
chmod 600 /etc/mosquitto/passwd
systemctl reload mosquitto
sleep 2

echo "== 2. Dossier flexibilite (téléchargé depuis la branche main du dépôt public)"
DEPOT="${DEPOT:-https://github.com/bastianglld/nilm-nbiot-home-assistant/archive/refs/heads/main.tar.gz}"
rm -rf /root/flexibilite /tmp/depot-nilm && mkdir -p /tmp/depot-nilm
curl -fsSL "$DEPOT" | tar -xz -C /tmp/depot-nilm --strip-components=1
mv /tmp/depot-nilm/flexibilite /root/flexibilite && rm -rf /tmp/depot-nilm
ls /root/flexibilite

echo "== 3. Installation de l'EMS"
bash /root/flexibilite/deploiement/installer-ems.sh > /root/installer-ems.log 2>&1 || { tail -30 /root/installer-ems.log; exit 1; }
chown root:ems /etc/ems /etc/ems/ems.env; chmod 640 /etc/ems/ems.env

echo "== 4. Vérifications"
systemctl is-active ems-enregistreur || true
journalctl -u ems-enregistreur -n 3 --no-pager -o cat || true
systemctl list-timers 'ems-*' --no-pager | head -4
echo "-- planning tout de suite (test des prix depuis Azure)"
systemctl start ems-planning.service || true
journalctl -u ems-planning -n 8 --no-pager -o cat || true
ls /opt/ems/prix || true
echo
[ -n "$MDP_EMS" ] && echo "Mot de passe du compte ems (à noter, aussi dans /etc/ems/ems.env) : $MDP_EMS"
echo "Terminé."
