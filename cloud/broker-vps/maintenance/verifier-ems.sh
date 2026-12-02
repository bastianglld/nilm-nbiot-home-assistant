#!/bin/bash
# Vérifie l'EMS sur le serveur : services, planning forcé tout de suite, ligne publiée, prix, historique.
# Azure > VM > Exécuter la commande > RunShellScript (ou sudo bash verifier-ems.sh). Essai réel : 2 décembre 2026.
# Aucun mot de passe n'est affiché.
echo "===== 1. EMS INSTALLE ? ====="
systemctl list-timers 'ems-*' --no-pager
systemctl is-active ems-enregistreur
systemctl status ems-enregistreur --no-pager | sed -n 3p
echo
echo "===== 2. PLANNING FORCE MAINTENANT ====="
systemctl start ems-planning.service
sleep 5
journalctl -u ems-planning --since "-2 min" --no-pager -o cat
echo
echo "===== 3. PLANNING PUBLIE (ligne exacte apres '->') ====="
journalctl -u ems-planning --since "-2 min" --no-pager -o cat | grep -- '->' | tail -1
echo
echo "===== PRIX TELECHARGES ====="
ls -la /opt/ems/prix 2>/dev/null
echo
echo "===== HISTORIQUE (5 dernieres lignes) ====="
wc -l /opt/ems/historique.csv 2>/dev/null; tail -5 /opt/ems/historique.csv 2>/dev/null
