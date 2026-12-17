#!/usr/bin/env bash
set -euo pipefail

dir="$(mktemp -d)"
trap 'rm -rf "$dir"' EXIT
chmod 755 "$dir"
openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -subj "/CN=test ca" -keyout "$dir/ca.key" -out "$dir/ca.pem" 2>/dev/null
openssl req -newkey rsa:2048 -nodes -subj "/CN=127.0.0.1" -keyout "$dir/server.key" -out "$dir/server.csr" 2>/dev/null
openssl x509 -req -in "$dir/server.csr" -CA "$dir/ca.pem" -CAkey "$dir/ca.key" -CAcreateserial -days 3650 \
	-extfile <(printf 'subjectAltName=IP:127.0.0.1\n') -out "$dir/server.pem" 2>/dev/null
openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -subj "/CN=other ca" -keyout "$dir/other.key" -out "$dir/other.pem" 2>/dev/null
chmod 644 "$dir"/*
chown -R mysql:mysql "$dir"

mysql_install_db --no-defaults --user=mysql --datadir="$dir/data" --auth-root-authentication-method=normal >/dev/null
mysqld --no-defaults --user=mysql --datadir="$dir/data" --socket="$dir/sock" --pid-file="$dir/pid" \
	--bind-address=0.0.0.0 --port=3307 --skip-name-resolve --character-set-server=utf8mb4 --plugin-load-add=auth_ed25519 \
	--ssl-ca="$dir/ca.pem" --ssl-cert="$dir/server.pem" --ssl-key="$dir/server.key" --innodb-flush-log-at-trx-commit=0 \
	2> "$dir/log" &
pid=$!
trap 'kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null || true; rm -rf "$dir"' EXIT

for _ in $(seq 1 100); do
	mysqladmin --no-defaults --socket="$dir/sock" -uroot ping >/dev/null 2>&1 && break
	sleep 0.2
done
mysql --no-defaults --socket="$dir/sock" -uroot <<'SQL' || { cat "$dir/log"; exit 1; }
CREATE DATABASE amxx;
CREATE USER 'test'@'%' IDENTIFIED BY 'secret';
CREATE USER 'admin'@'%' IDENTIFIED BY 'secret';
GRANT ALL ON *.* TO 'admin'@'%';
CREATE USER 'few'@'%' IDENTIFIED BY 'secret' WITH MAX_USER_CONNECTIONS 2;
CREATE USER 'single'@'%' IDENTIFIED BY 'secret' WITH MAX_USER_CONNECTIONS 1;
CREATE USER 'ed'@'%' IDENTIFIED VIA ed25519 USING PASSWORD('secret');
GRANT ALL ON amxx.* TO 'test'@'%';
GRANT ALL ON amxx.* TO 'ed'@'%', 'few'@'%', 'single'@'%';
SQL

export DB_HOST=127.0.0.1:3307 DB_REMOTE=127.0.0.2:3307 DB_USER=test DB_PASS=secret DB_NAME=amxx DB_CERTS="$dir" DB_ED25519=ed DB_ADMIN=admin
"$@"
