#!/bin/sh

DEBIAN_FRONTEND=noninteractive apt update
DEBIAN_FRONTEND=noninteractive apt upgrade -y

apt-get install -y git
apt-get install -y build-essential

echo "export PATH=/home/vagrant/os-challenge-common/:$PATH" >> /home/vagrant/.bashrc

echo "bootstrap.sh done"

