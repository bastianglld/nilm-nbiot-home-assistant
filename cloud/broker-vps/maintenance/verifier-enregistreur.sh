#!/bin/bash
# Vérifie que l'enregistreur de l'EMS reçoit les mesures. À lancer après avoir publié une mesure sur
# nilm/maison/etat (simulateur ou MQTT Explorer : compte simulateur, QoS 1, sans retain).
echo "===== ENREGISTREUR (journal des 30 dernieres minutes) ====="
journalctl -u ems-enregistreur --since "-30 min" --no-pager -o cat | tail -20
echo
echo "===== HISTORIQUE (5 dernieres lignes) ====="
wc -l /opt/ems/historique.csv; tail -5 /opt/ems/historique.csv
