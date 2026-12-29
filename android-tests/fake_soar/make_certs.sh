#!/bin/sh
# Makes a throw-away certificate authority and a server certificate for the fake Soar Studio.
# Usage: make_certs.sh <out-dir>. Valid for 2 days; the key never leaves the test run.
set -eu
out=$1
mkdir -p "$out"
cd "$out"
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj "/CN=LK8000 emulator tests throw-away CA" \
  -keyout ca.key -out ca.pem -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" 2>/dev/null
openssl req -newkey rsa:2048 -nodes -subj "/CN=fake-soar" -keyout server.key -out server.csr 2>/dev/null
printf 'subjectAltName=IP:10.0.2.2,IP:127.0.0.1,DNS:localhost\nbasicConstraints=CA:FALSE\nextendedKeyUsage=serverAuth\n' > ext.cnf
openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 2 -extfile ext.cnf -out server.pem 2>/dev/null
cat server.pem ca.pem > chain.pem
# Android's store names each authority by its old-style subject hash
cp ca.pem "$(openssl x509 -subject_hash_old -noout -in ca.pem).0"
ls "$out"/*.0
