#!/bin/bash
# Port 8884 réservé au module NB-IoT : autorité (CA) privée ECDSA P-256 + certificat du broker
# avec l'adresse IP dans le SAN.
#
# Pourquoi : AT#MQTTCONNECT du ST87M01 n'accepte qu'une adresse IP. Le certificat Let's Encrypt
# du port 8883 est établi pour le nom DNS, donc le module le refuse (+CME ERROR: 3113).
# Le 8883 (Let's Encrypt, utilisé par Home Assistant) n'est pas modifié.
#
# Usage : sudo bash ajouter-tls-module-8884.sh IP_PUBLIQUE NOM_DNS
# Sur Azure (RunShellScript, sans argument possible) : remplir IP et H ci-dessous.
# Ouvrir aussi le port 8884 (TCP, entrant) dans le groupe de sécurité réseau de la VM.
# À la fin, le script affiche la CA (publique) à charger dans le module avec AT#TLSCERTADD.
set -e
IP="${1:-IP_PUBLIQUE_DU_VPS}"
H="${2:-NOM_DNS_DU_VPS}"
case "$IP" in *[!0-9.]*|"") echo "Donner l'IP publique du serveur"; exit 1;; esac
D=/etc/mosquitto/certs-module
CONF=/etc/mosquitto/conf.d/nilm.conf
mkdir -p $D; cd $D

# 1. CA privée (créée une seule fois, valable 10 ans)
if [ ! -f ca.key ]; then
  openssl ecparam -name prime256v1 -genkey -noout -out ca.key
  openssl req -x509 -new -key ca.key -sha256 -days 3650 -subj "/O=Projet NILM M1/CN=NILM M1 CA" \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" -out ca.crt
  echo "== CA creee =="
else
  echo "== CA deja presente, conservee =="
fi

# 2. Certificat du broker (ECDSA P-256, IP + nom DNS dans le SAN, 3 ans)
openssl ecparam -name prime256v1 -genkey -noout -out broker.key
openssl req -new -key broker.key -subj "/CN=$IP" -out broker.csr
cat > ext.cnf <<EOF
basicConstraints=CA:FALSE
keyUsage=critical,digitalSignature,keyAgreement
extendedKeyUsage=serverAuth
subjectAltName=IP:$IP,DNS:$H
EOF
openssl x509 -req -in broker.csr -CA ca.crt -CAkey ca.key -CAcreateserial -days 1095 -sha256 -extfile ext.cnf -out broker.crt
rm -f broker.csr ext.cnf
chown -R mosquitto:mosquitto $D
chmod 600 ca.key broker.key

# 3. Listener 8884 dans Mosquitto (ajouté une seule fois)
if ! grep -q '^listener 8884' $CONF; then
  {
    echo ""
    echo "# Port TLS réservé au module NB-IoT (CA privée, IP dans le certificat)"
    echo "listener 8884 0.0.0.0"
    echo "cafile $D/ca.crt"
    echo "certfile $D/broker.crt"
    echo "keyfile $D/broker.key"
    if grep -rqs '^per_listener_settings true' /etc/mosquitto/; then
      echo "allow_anonymous false"
      echo "password_file /etc/mosquitto/passwd"
      echo "acl_file /etc/mosquitto/acl"
    fi
  } >> $CONF
  echo "== listener 8884 ajoute =="
fi

systemctl restart mosquitto; sleep 2
echo "== MOSQUITTO =="; systemctl is-active mosquitto
echo "== PORTS =="; ss -ltn | grep -E '1883|8883|8884'
echo "== TEST TLS LOCAL (doit finir par Verify return code: 0) =="
timeout 10 openssl s_client -connect 127.0.0.1:8884 -CAfile $D/ca.crt -verify_ip $IP </dev/null 2>/dev/null | grep -E "Peer signature type|Protocol|Cipher is|Verify return"
echo "== CERTIFICAT BROKER =="
openssl x509 -in broker.crt -noout -subject -issuer -enddate -ext subjectAltName
echo "== CA A CHARGER DANS LE MODULE (ca.crt, publique) =="
cat ca.crt
