# The log receiver

The OBS plugin can send its log files to a server of your own as they are written (X70 Head window, System,
"Logs to your server"): the session log and its events, the shake test's files, OBS's own log, and the head's
report at the start and the end of a service. This folder is the server's side: one Python file, no packages.

It only appends bytes to files under its own folder. It listens on the machine itself (127.0.0.1); the web server
that is already there (Caddy) puts HTTPS in front. It takes one request at a time, 1 MiB at most, keeps 1.5 GB at
most (oldest files go first), and the service file holds it to a fifth of one processor and 96 MB, so it stays out
of the way of whatever else the machine does.

## Install (about five minutes, as root)

Nothing goes into any website's folder.

```sh
install -d /opt/x70-telemetry
install -m 644 x70_telemetry.py /opt/x70-telemetry/
install -d -m 700 /etc/x70
( umask 077; head -c 32 /dev/urandom | base64 | tr -d '+/=\n' > /etc/x70/read_key )
install -m 644 x70-telemetry.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable --now x70-telemetry
curl -s http://127.0.0.1:8091/x70/v1/health        # ok
```

Then add the site block of `Caddyfile.snippet` to `/etc/caddy/Caddyfile` under a host name of its own (so no
other site's block is touched), and:

```sh
caddy validate --config /etc/caddy/Caddyfile && systemctl reload caddy
curl -s https://<your host>/x70/v1/health           # ok
```

## Accepting the OBS PC (nobody types a key)

On the OBS PC: X70 Head window, System, "Logs to your server", and the switch on (the address `https://<your
host>` is already there when the plugin's release was built with it). The PC makes a key of its own and asks to
be accepted.

The easy way: put the OBS PC's computer name in the service file (`--auto-accept <name>`) before it first asks.
The first key that asks under that name is accepted by itself, and nothing else is needed. A second key under the
same name is not.

By hand instead: the PC's card shows a six-character code. Here:

```sh
X="python3 /opt/x70-telemetry/x70_telemetry.py --dir /var/lib/x70-telemetry"
$X --pending                      # who is asking, and their codes
$X --accept <device> <code>       # the code must be the one the PC shows
$X --forget <device>              # that PC may no longer write
```

Within half a minute the PC starts sending. The server keeps only the SHA-256 of the PC's key, and a key writes
under its own device name only. A PC that asks and is not accepted within a day is dropped; eight may wait at most.

`/etc/x70/read_key` is for whoever reads the logs. It cannot write. Keep it out of chats, repositories and
command lines. To change it, write a new line into the file and `systemctl restart x70-telemetry`.

## Reading

```sh
curl -s -H @hdr "https://<your host>/x70/v1/list?dev=OBS-PC"
curl -s -H @hdr "https://<your host>/x70/v1/file?dev=OBS-PC&name=<file>&from=<bytes already read>"
curl -s -H @hdr "https://<your host>/x70/v1/events?dev=OBS-PC&from=0"
```

`hdr` is a file with the one line `Authorization: Bearer <read key>`. An answer carries 8 MiB at most; the
`X-Size` header is the file's whole size, so ask again from where the last answer ended.

On the machine itself the files are in `/var/lib/x70-telemetry/<device>/`. Each event (a service began or ended, a
shake test finished) is also one small file in `/var/lib/x70-telemetry/_notify/`, for a script that wants to pass
them on; delete them once handled.

The logs name the camera head's address on the church's own network and the Windows user's folder. They are for
the owner's server only.

## Remove

```sh
systemctl disable --now x70-telemetry
rm -r /etc/systemd/system/x70-telemetry.service /opt/x70-telemetry /etc/x70 /var/lib/private/x70-telemetry
```

and take its site block out of the Caddyfile.
