# Running your own server

A [visit with a code](usage.md#over-the-internet) needs a server that introduces the two computers.
Normally that is `exchange.blooddesk.app`, with `stun.cloudflare.com` to find out what a router shows to
others. You can run both yourself. Visits by name or IP address need no BloodDesk server at all.

Your own server can do one thing more: if two networks block a direct connection, it
[carries the visit](#the-relay). Otherwise screen, sound and input travel directly between the two
computers. It does nothing for anyone who does not have [its key](#the-key), and it needs no database.

There are three ways to run it:

- [With a domain](#set-it-up). This is the usual way: the server gets its certificate for HTTPS by itself.
- [Without a domain](#without-a-domain), over HTTP, for example at home.
- Behind your own reverse proxy, if something else already uses ports 80 and 443. That has a section further
  down.

## Set it up

You need a domain name and a Linux server with a public IPv4 address, Git, OpenSSL and
[Docker Engine](https://docs.docker.com/engine/install/) with Docker Compose. Put your own name in place of
`desk.example.com` everywhere below.

1. Point a name such as `desk.example.com` at the server. If your DNS provider can put a proxy in front
   of it, as Cloudflare does with the orange cloud, turn that off: it does not pass on UDP.
2. Open these ports in its firewall:

   | Port | For |
   |---|---|
   | 80 and 443, TCP | codes, and the certificate, which Caddy gets and renews by itself |
   | 3478, UDP | telling a computer which address its router shows (STUN), and the relay |

3. Start it. Run this on the server:

   ```sh
   git clone https://github.com/davutac/blooddesk.git
   cd blooddesk/exchange
   touch .env
   chmod 600 .env
   echo "DOMAIN=desk.example.com" >> .env
   echo "SERVER_KEY=$(openssl rand -hex 16)" >> .env
   docker compose up -d --build
   cat .env
   ```

   The last line shows the file `.env` with [the key](#the-key) that was made for your server. Keep it
   private.

4. On **both** computers, open Settings in BloodDesk, click "Change" next to Server, type `desk.example.com`
   and the key, and click "Save". To go back, save the server empty.

From then on, those computers use neither `exchange.blooddesk.app` nor `stun.cloudflare.com` for codes.
Both sides have to name the same server, or the code is not found.

To see whether the server answers, run `curl -I https://desk.example.com`. The answer should be `403`, because
that question comes without the key. If you get an error instead, check the name, the firewall and
`docker compose logs caddy`. This only tests the part for codes over HTTPS. To test the rest, visit one
computer from the other with a code.

## The key

Your server only works for computers that have its key: to leave or enter a code, to find out what a router
shows, and for the relay. Give it to those you want to visit or be visited by with a code. It does not let
anyone into a computer: that still takes the code, and someone there has to click "Allow".

BloodDesk never sends the key, only a proof for each request that it has it. Use a random one like the one
made above, because whoever can watch the connection could try short or common ones on such a proof. A key
has 16 to 128 characters: letters without accents, digits or the usual signs, but no spaces.

To lock someone out, put another `SERVER_KEY` into the file `.env`, in place of the old one. Then type the new
one into the computers that should go on. A direct visit that is already running does not end with that: click
"Disconnect" on Home for that.

A change in `.env` only counts once you have run the command for your setup, in `blooddesk/exchange`:

| Your setup | Command |
|---|---|
| With a domain | `docker compose up -d` |
| Behind your own reverse proxy | `docker compose up -d exchange` |
| Without a domain | `docker compose -f compose.http.yaml up -d` |

## The relay

Once someone has clicked "Allow", both computers try to reach each other directly. If that has not worked
after three seconds, they try your server too. They take the first route that works, and stay on it unless the
connection drops. Then they try every route again. "Statistics" says "relayed" while the visit goes through
your server.

The server passes on encrypted packets. It cannot see or change what is in them, and they do not tell it the
name of your computer.

A relayed visit uses your server's traffic twice, once in and once out: at 20 Mbit/s that is 20 in and 20 out,
or about 18 GB an hour in total. There is no cap unless you set one in the file `.env`. It is in megabits a
second, counts what the server sends out, and is for all relayed visits together:

```sh
RELAY_MBIT=100
```

[Apply the change](#the-key) with the command for your setup. BloodDesk makes do with what it gets and lowers
the quality, but if the cap is too low for the visits, the picture becomes unusable. With `RELAY_MBIT=0` the
server relays nothing.

- One computer can have one relayed visitor at a time. Others can still visit it directly.
- Both computers need IPv4 to reach the relay, and a network that lets UDP out to port 3478.
- The relay needs a public IPv4 address. [Without a domain](#without-a-domain) says what that means at home.

## Update it

In `blooddesk/exchange`, run `git pull`, and then the command for your setup:

| Your setup | Command |
|---|---|
| With a domain | `docker compose pull caddy && docker compose up -d --build` |
| Behind your own reverse proxy | `docker compose up -d --build exchange` |
| Without a domain | `docker compose -f compose.http.yaml up -d --build` |

This also gets security fixes for Node, and for Caddy if you use it. So do it now and then even if BloodDesk
has nothing new.

- **Direct visits** go on.
- **Relayed visits** try for five minutes to connect again.
- **Codes** that nobody has entered yet stay good: the computer that shows the code leaves it there again. If a
  visitor was just coming in and it fails, get a new code.

## Without a domain

At home, or if you have no domain, the server also works over HTTP. You need a Linux computer with Git,
OpenSSL and [Docker Engine](https://docs.docker.com/engine/install/) with Docker Compose. A NAS that has these
will do.

1. Start it. Run this on the server:

   ```sh
   git clone https://github.com/davutac/blooddesk.git
   cd blooddesk/exchange
   touch .env
   chmod 600 .env
   echo "SERVER_KEY=$(openssl rand -hex 16)" >> .env
   docker compose -f compose.http.yaml up -d --build
   cat .env
   ```

   The last line shows [the key](#the-key). Keep it private.

2. On **both** computers, open Settings in BloodDesk and click "Change" next to Server. Type the address of the
   server with `http://` and the port, such as `http://192.168.178.20:8787`, and the key. Click "Save". Without
   `http://`, BloodDesk asks over HTTPS and does not find it.
3. To use it from outside your home too, have your router forward TCP port 8787 and UDP port 3478 to the
   server. Then type the public address or name of your router on **both** computers instead, such as
   `http://203.0.113.5:8787`. Check that the computers at home reach it there too: not every router allows
   that.

If something else has port 8787, add a line such as `PORT=8788` to `.env` and [apply the change](#the-key).
Type and forward that port instead of 8787 then.

- **What you give up.** Whoever can watch the connection sees what the [server sees](#good-to-know), and can
  disturb a code while it is in use. The code itself is never sent, and the messages and the visit stay
  encrypted. Without the key they cannot use the server either, nor find out the code from what they
  recorded.
- **No relay at a private address.** With an address such as `192.168.178.20` in Settings, the server works for
  codes but never carries a visit.
- **A server in the same home as one of the computers** may see that computer's address at home instead of
  the public one. Then a visit from outside may not find a direct route. If that is the computer being
  visited, the server does not carry the visit either.
- **No proxy in front of this one.** It would take everyone for the same computer.

## Behind your own reverse proxy

Use this if something else already has ports 80 and 443. Follow the steps [above](#set-it-up), with two
differences: your proxy gets the certificate, and instead of `docker compose up -d --build` you start only the
exchange:

```sh
docker compose up -d --build exchange
```

Leave `DOMAIN` in `.env` even so, because Docker Compose asks for it. UDP port 3478 has to reach the exchange
directly.

Then have your proxy forward the domain to `http://127.0.0.1:8787`. It has to:

- speak HTTPS, and set `X-Forwarded-Proto` to `https`
- add the visitor's address to the end of `X-Forwarded-For`, or everyone shares one limit
- pass on the path and the content of each request unchanged

With nginx:

```nginx
location / {
    proxy_pass http://127.0.0.1:8787;
    proxy_set_header Host $host;
    proxy_set_header X-Forwarded-Proto $scheme;
    proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
}
```

If BloodDesk says that the server did not accept a key that is right, check the first and the last of these.

If your proxy is not on port 443, add the port in Settings, as in `desk.example.com:8443`.

## Good to know

- **Who can use it.** Only those who have [its key](#the-key). The [limits](building.md#the-exchange) are the
  same as at `exchange.blooddesk.app`. They keep even those from trying many codes or taking all the room.
- **What it sees.** The IP address of both computers and that they have the same code, but not the code or
  the messages. For a relayed visit it also sees when and how much they send. It keeps all of that in memory,
  and writes nothing to a disk or a log. A proxy of your own, or the company you rent the server from, may
  keep records.
- **Certificates.** With HTTPS, it has to be one that both computers trust. Caddy's come from Let's Encrypt or
  ZeroSSL, which list every name they give one to in public.
- **Docker Desktop and rootless Docker** may hide where requests come from. Then everyone shares one limit,
  and STUN gives wrong answers. Use Docker Engine on Linux.
