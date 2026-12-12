#!/bin/sh
set -e
out=${1:-tests/data/x509}
tmp=$(mktemp -d)
mkdir -p "$out"
nb=20260101000000Z
na=20270101000000Z
ext() {
	printf '%s\n' "$@" > "$tmp/ext"
}
sign() {
	openssl x509 -req -in "$tmp/$1.csr" -CA "$out/$2.pem" -CAkey "$tmp/$2.key" -set_serial "$3" \
		-not_before "$nb" -not_after "$na" -extfile "$tmp/ext" $4 -out "$out/$1.pem" 2>/dev/null
}
csr() {
	openssl genpkey $2 -out "$tmp/$1.key" 2>/dev/null
	openssl req -new -key "$tmp/$1.key" -subj "/CN=$1" -out "$tmp/$1.csr"
}
selfsign() {
	openssl genpkey $2 -out "$tmp/$1.key" 2>/dev/null
	openssl req -new -x509 -key "$tmp/$1.key" -subj "/CN=$1" -set_serial 1 -not_before "$nb" -not_after "$na" \
		-addext basicConstraints=critical,CA:true \
		-addext keyUsage=critical,keyCertSign,cRLSign -out "$out/$1.pem" 2>/dev/null
}
selfsign root-rsa "-algorithm RSA -pkeyopt rsa_keygen_bits:2048"
selfsign root-ed "-algorithm ED25519"
csr inter "-algorithm EC -pkeyopt ec_paramgen_curve:P-384"
ext 'basicConstraints=critical,CA:true,pathlen:0' 'keyUsage=critical,keyCertSign'
sign inter root-rsa 2 -sha256
leafext='basicConstraints=critical,CA:false
keyUsage=critical,digitalSignature
extendedKeyUsage=serverAuth
subjectAltName=DNS:example.test,DNS:*.wild.test,IP:10.0.2.15'
csr leaf "-algorithm EC -pkeyopt ec_paramgen_curve:P-256"
ext "$leafext"
sign leaf inter 3 -sha384
csr leaf-ed "-algorithm ED25519"
sign leaf-ed inter 4 -sha256
csr leaf-rsa "-algorithm RSA -pkeyopt rsa_keygen_bits:2048"
sign leaf-rsa root-ed 5 ""
csr client "-algorithm EC -pkeyopt ec_paramgen_curve:P-256"
ext 'keyUsage=critical,digitalSignature' 'extendedKeyUsage=clientAuth' 'subjectAltName=DNS:example.test'
sign client inter 6 -sha256
csr fake-ca "-algorithm EC -pkeyopt ec_paramgen_curve:P-256"
ext 'basicConstraints=critical,CA:false' 'subjectAltName=DNS:x.test'
sign fake-ca inter 7 -sha256
csr under-fake "-algorithm EC -pkeyopt ec_paramgen_curve:P-256"
ext "$leafext"
sign under-fake fake-ca 8 -sha256
csr inter2 "-algorithm EC -pkeyopt ec_paramgen_curve:P-256"
ext 'basicConstraints=critical,CA:true' 'keyUsage=critical,keyCertSign'
sign inter2 inter 9 -sha256
csr deep "-algorithm EC -pkeyopt ec_paramgen_curve:P-256"
ext "$leafext"
sign deep inter2 10 -sha256
csr nosan "-algorithm EC -pkeyopt ec_paramgen_curve:P-256"
ext 'keyUsage=critical,digitalSignature'
sign nosan inter 11 -sha256
