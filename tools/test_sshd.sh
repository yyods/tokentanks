# Real SSH servers for tests, in WSL. They are only unpacked, not installed, serve nobody but this user of this computer, and end
# by themselves:  wsl.exe -e bash test_sshd.sh <version> <port> <seconds> <public key that may start the command> [more settings]
# Version 8.9 is the one of Ubuntu 22.04, 9.6 the one of 24.04. It prints the user and the server's public key.
set -e
version=$1 port=$2 seconds=$3 key=$4 more=$5
folder=/var/tmp/tokentanks-ssh/$version
mkdir -p "$folder/$port" && cd "$folder"
if [ ! -x root/usr/sbin/sshd ]; then
    ubuntu=http://archive.ubuntu.com/ubuntu
    release=$([ "$version" = 8.9 ] && echo jammy || echo noble)
    # The small library is the one of 24.04 for both: that of 22.04 would need two more packages
    for part in noble $release-updates; do curl -sfL --max-time 60 "$ubuntu/dists/$part/main/binary-amd64/Packages.gz"; done | zcat > index 2> /dev/null || true
    for package in tcp-wrappers/libwrap0_ openssh/openssh-server_$version; do # the server comes last: once it is there, nothing is fetched again
        name=$(sed -n "s|^Filename: \(pool/main/./$package\)|\1|p" index | tail -1) # the last one is the newest
        [ -n "$name" ] || { echo "$ubuntu does not answer. Try again in a few minutes" >&2; exit 1; }
        curl -sfL --max-time 60 -o package.deb "$ubuntu/$name"
        dpkg -x package.deb root
    done
    rm package.deb index
fi
export LD_LIBRARY_PATH=$folder/root/usr/lib/x86_64-linux-gnu:$folder/root/lib/x86_64-linux-gnu
[ -f host ] || ssh-keygen -q -t ed25519 -N '' -C '' -f host
cd "$port"
printf '#!/bin/sh\necho "Something that a shell says"\nexec cat\n' > command && chmod 700 command
echo "restrict,command=\"exec $PWD/command\" ssh-ed25519 $key TokenTanks panel" > authorized_keys
cat > settings <<END
Port $port
ListenAddress 127.0.0.1
HostKey $folder/host
PidFile $PWD/pid
AuthorizedKeysFile $PWD/authorized_keys
StrictModes no
UsePAM no
PasswordAuthentication no
KbdInteractiveAuthentication no
LogLevel VERBOSE
$(printf "$more")
END
[ ! -f pid ] || kill "$(cat pid)" 2> /dev/null || true
setsid nohup timeout "$seconds" "$folder/root/usr/sbin/sshd" -D -e -f "$PWD/settings" > log 2>&1 < /dev/null &
for i in 1 2 3 4 5 6 7 8 9 10; do grep -q "Server listening" log 2> /dev/null && break; sleep 0.2; done
grep -q "Server listening" log || { cat log >&2; exit 1; }
echo "$(id -un) $(cut -d' ' -f2 ../host.pub)"
