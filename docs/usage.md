# Using BloodDesk

**macOS asks for two permissions** on the computer you want to control: Screen Recording to show it,
Accessibility to control it. Home has a button for each, and one to reopen BloodDesk afterwards: macOS
gives a permission to a program only when it starts.

If a switch is on but BloodDesk still says it is not allowed, the switch belongs to an earlier build.
Remove BloodDesk from the list with the minus button and allow it again. Builds signed with a certificate
of the same team keep their permissions, and so do releases. `scripts/package-mac.sh` uses your "Apple
Development" one if you have it.

**Updates.** BloodDesk looks for a newer version on GitHub when it starts and every six hours, and says so
on Home. "Update" there gets it, puts it in the place of this one and starts it. Nothing happens without
that click. It ends open connections, so BloodDesk says when there are any. Every release is signed, and
one with a wrong signature is turned down. "Look for updates" in Settings turns the looking off, and
`blooddesk update` does it all in a terminal. BloodDesk has to be in a folder it may write to, so not in
the disk image it came in.

- On Windows, "Share in the background" and "Administrator prompts" run a copy in `Program Files`. When the
  window opens and that copy is older, however the newer version got here, BloodDesk replaces it and starts
  the service again. Windows asks for an administrator for that. If nobody allows it, BloodDesk asks again at
  its next start. Visits through the service end with it, and can begin again right away.
- On a Mac, the new version also takes over the part in the background when its window opens, or right after
  `blooddesk update`, and macOS asks nobody for that. While someone is visiting, it waits until they leave.

**Uninstalling** on Windows, from the list of installed apps, also removes what runs in the background, the
helper and the virtual monitor. Windows asks for an administrator if any of them is there. Your settings stay
in `%APPDATA%\BloodDesk`.

**Tabs.** Home is always the first one. It shows this computer with its password, and all the others.
A computer with an open tab says so there, and leads back to its tab instead of connecting a second time.
A green dot marks the tabs that are connected.
The plus, or Command-T, goes there for the next address. Command-W closes a tab, but never Home. On
Windows both work with Ctrl.

**Connecting.** Hover over a computer on Home and click Connect, double-click the computer, or select it
with Tab and press Enter. You can also type a computer name or IP address and press Enter. Click an
address under your own computer's name to copy it. If two addresses are shown, each copies separately.

### Over the internet

Use the same version on both computers, including any copy running in the background. Restart an
older background host after upgrading. Invites from earlier builds that used public address lookup
are incompatible. Share the codes privately with someone you know. A code can include the sender’s
public IP address and port, and each computer can see the other’s address when connected. Keep
both computers online through the exchange.

1. **Host** — Click **Copy invite** on the computer to be visited. Once it says **Invite copied**,
   paste the invite into your private conversation and send it.
2. **Visitor** — Copy the invite from the conversation and click **Paste invite** in BloodDesk.
   When it says **Reply copied**, paste that reply back into the conversation and send it. Leave the tab open.
3. **Host** — Copy the visitor’s reply and click **Paste reply** to approve that visitor.
   Give them the password separately, for example by voice.

**Visitor** — Compare the fingerprint in the password prompt with the one on the host’s Home tab
through a trusted channel, then type the password and press Enter. Internet visits always require a
password, even when the host allows password-free visits on the local network.

An invite lasts five minutes and admits one visitor. **Cancel** on the host stops a pending invite.
After connection, use **Disconnect** on Home. A new visit needs a new exchange, including when
the host runs in the background. For unattended access, use a direct address through a VPN.

If you copy something else while the connection starts, BloodDesk leaves it alone. Choose **Copy invite**
or **Copy reply** again. You can also paste a code in the address field and press Enter. BloodDesk keeps
codes out of clipboard sharing and recent connections. An internet visit shares only text copied
after clipboard sharing starts. BloodDesk remembers the computer’s identity and preferences after a
successful visit. Keep codes and passwords out of public chats and logs.

**How it connects.** BloodDesk reads the network settings on each computer. It can use a public
IPv4 address, ask the local IPv4 router for a temporary port, or use global IPv6 addresses on both
computers. If the host can only connect out, the visitor can offer a reachable IPv4 address in
the reply. The host then starts the connection when you approve it. The controls and password
step are the same in either direction.

The invite flow uses no public STUN server, directory, relay or DNS lookup. You choose how to
exchange the codes. Screen, sound and input travel directly between the two computers. The
separate GitHub update check can be disabled in **Settings → Look for updates**.

**Temporary ports.** Creating or accepting an invite can ask your own router for a UDP mapping
using [PCP](https://www.rfc-editor.org/rfc/rfc6887.html) or [NAT-PMP](https://www.rfc-editor.org/rfc/rfc6886.html).
BloodDesk requests two minutes at a time and accepts leases from 30 seconds to five minutes.
It renews a lease as needed and requests removal when the last invite or visit using that port
ends. If the app quits unexpectedly or the removal packet gets lost, the router’s lease expires
on its own. BloodDesk never requests a permanent rule or maps the ordinary LAN port.

The host signs the invite. Both computers use one-time keys to check the reply and the direct
connection. BloodDesk checks the host’s identity against the invite before asking for the password.
The host listens on a separate temporary UDP port for these visits. An invite alone cannot start a login.

**If it fails.** A router may lack PCP and NAT-PMP, block inbound UDP, or sit behind another router
or your provider’s NAT. If neither computer can offer a reachable IPv4 address and the two cannot
connect over IPv6, try a different network or use a direct address through a VPN. There’s no
automatic relay. If either computer changes networks, start again with a fresh invite.

### Passwords and permissions

**Getting in.** A computer lets a visitor in with its password. The password is new at every start and
after every visit, unless you set your own. You can also let everybody on your own network in without
a password. That is off until you turn it on.

On a first visit, compare the fingerprint in the password prompt with the one in Settings on the other
computer. The button next to the fingerprint in Settings copies it. If BloodDesk warns that the identity
has changed, close the tab unless you can verify the new fingerprint.

To set a password, choose "My own" in Settings. The eye shows or hides what you type. Save applies the
change and Escape discards it. Once you have set a password, the pencil on Home opens the editor.

**Several visitors.** Up to eight people can be in the same computer at once. They see the same picture,
which is as large as the largest of their screens can use and as heavy as the slowest of their
connections carries. They share one mouse and one keyboard, and choosing a display or a size changes it
for everyone. Home shows who is there, each with a "Disconnect" of their own.

**Who comes and goes.** When someone connects or disconnects, a drop of blood at the bottom of the screen
spreads into a pill that says so for a few seconds, whatever program is in front and whether BloodDesk has a
window open or not. Several of them stack up, the newest at the bottom. They take neither clicks nor the
keyboard, and only fade when the system asks for less motion. While the computer is locked, they wait until
someone unlocks it.

**Permissions.** The computer being visited decides whether a visitor may use the mouse, the keyboard,
the clipboard and the sound. Settings has the four switches for everyone new. While someone is connected,
Home has the same four just for them, and BloodDesk remembers that for their next visit. A visitor can
switch any of them off for themselves under Options, which is remembered for each computer, but nobody
gets more than the other computer allows. Whoever sits at that computer comes first: while they use their
mouse, and for a second after, the visitor's mouse does nothing there.

While another program is in front, the click that brings BloodDesk back only does that. The remote computer
gets the ones after it.

**The pointer.** A visitor who uses the mouse sees it in the shape it has over there: a hand on a link, a bar
in text, nothing where a program hides it. Without the mouse it keeps a shape of its own. Windows has no
pointer on a computer without a mouse, so there BloodDesk turns on Mouse Keys while a visitor uses the
mouse, and off again afterwards. Meanwhile the number pad moves the pointer when Num Lock is off.

**Pointing.** A visitor who may not use the mouse, or switched it off for themselves, can still show what
they mean: click somewhere in the picture, or hold the button down and drag. Whoever sits at that computer
sees a pointer there with the visitor's name, in a colour that this connection got at random. It disappears
five seconds after the visitor lets go, or when someone there clicks on it. That click also reaches what is
under the pointer. Both computers need a BloodDesk that knows about pointing.

**Picture.** Fast favours speed, Quality favours sharp text, and Auto follows the connection. Auto sends 60
pictures a second, and up to 120 when both screens show that many, the picture has at most five megapixels
and the connection carries the extra bits, so that none of them is less sharp. AV1 is used when both
computers have it in hardware, otherwise HEVC. There is no software fallback, so both need a graphics chip
that can do one of the two.

**HDR.** When the display being shared is in HDR and one of your screens can show HDR, the picture comes in
HDR, in ten bits. White stays as bright as the rest of your screen, and only what is brighter than white
over there is brighter here. A virtual monitor switches to HDR by itself for such a visit, given Windows
11 22H2 or newer. A real monitor stays the way its owner set it. A Mac shares in HDR whenever its display
can show it. Quality then gives up some sharpness at the edges of coloured text, so for that turn "HDR"
off under Options. The statistics say "HDR" next to the codec while it is on.

**Resolution.** Options lists the sizes a Windows computer's display can take. BloodDesk remembers your
choice for each computer, and gives the display its own size back when the visit ends. A computer without
a monitor takes the size that suits your screen by itself. Changing it needs the mouse permission.

**Virtual monitor.** Windows draws only 12 to 28 pictures a second for a computer without a monitor.
Settings there offers a virtual one: it appears when someone visits, in the size of their screen, and
goes away seconds after they leave, or once a real monitor is connected. Until a visit needs it, Windows
does not see a second graphics adapter. Turning it on installs BloodDesk's own display driver, so Windows
asks for an administrator. The driver is not signed by a company. BloodDesk makes a certificate for it
on that computer, has Windows trust it, and throws the key away, so nothing else can be signed with it.
Turning it off removes the driver and the certificate. `blooddesk monitor on` and `off` do the same.

**Administrator prompts.** Windows hides these prompts and its lock screen from ordinary programs, and
keeps programs that run as administrator out of their reach. With "Administrator prompts" on in Settings,
visitors can see and use all of them, as far as you allow the mouse and the keyboard. Turning it on asks
for an administrator once. It copies BloodDesk to `Program Files` and registers a helper there, which
Windows starts for a visit and which ends with it. The helper takes no orders from the network, only from
a program that is identical to it, so it has to be updated along with BloodDesk. Keep in mind that whoever knows
the password can then do everything an administrator can. `blooddesk helper on` and `off` do the same.

**In the background.** With "Share in the background" on in Settings, a computer can be visited without
the window being open. While this is on, "Share this computer" stays the way you left it, also after a
restart.

- On Windows it starts with the computer, so visitors get in before anyone has signed in. Turning it on
  asks for an administrator once. It copies BloodDesk to `Program Files`, registers a service there and
  lets that copy through the firewall on private networks. "Administrator prompts" comes along, because
  nobody could use the sign-in screen without it. While nobody is signed in, BloodDesk runs with the
  rights of Windows itself.
- On a Mac it starts when you sign in, and never shows in the Dock. macOS lists it under Login Items,
  where it can be turned off too.

While it is on, a drop of blood in the menu bar, or next to the clock on Windows, shows it. The drop is grey
while nobody can connect, and has a green dot while someone is connected. Its menu says who that is, opens
BloodDesk and turns "Share this computer" on and off. On Windows a click on the drop opens BloodDesk too. Windows
puts new icons under the small arrow there; drag it out to always see it. It shows up once the owner has
signed in, and if someone was visiting at that moment, once they have left.

Set your own password for this: nobody can read a new one off a screen they are not at. A computer that
sleeps cannot be reached. `blooddesk service on` and `off` do the same.

**Statistics.** "Statistics" under Options puts numbers over the picture: size and codec, frame
rate, bitrate, delay, decoding time, round trip, network queue, packet loss and sound. Delay runs from
the capture over there to the screen here. A frame is only sent when something changes, so a still
screen shows close to 0 fps. Sound says how much of it waits to be played, and how often it ran out.

**Sound.** The computer in front of you keeps about 30 ms of it in reserve, and more on a network that
needs it. If each of two computers visits the other, only one of them can be heard at a time, because
otherwise both would hear themselves.

**Full screen** goes on and off with Control-Command-F on macOS and Ctrl+Alt+Enter on Windows, at home as
well as during a visit. A button near the top right corner leaves it too. Over a remote screen it goes away
after a moment, and comes back when you move the mouse into that corner.

`blooddesk --help` lists what it can do in a terminal, such as sharing without a window.
`blooddesk connect INVITE` opens the reply tab and always asks for the password. Pasting an invite
on Home keeps it out of your shell history.

## Limits

- Ordinary connections by name or address need an IPv4 route to the host, normally on UDP 47800.
  [Internet invites](#over-the-internet) can also use IPv6 and use separate UDP ports.
- Desktop traffic and password proofs are encrypted. The public information in an invite or reply
  is visible to anyone who has the code. Blood’s cryptography and the
  invitation protocol **have not been independently audited**.
- The clipboard carries text only.
- What you decide for one visitor is a convenience, not a lock. BloodDesk knows them again by their
  settings, so after deleting those they count as new. Keep someone out with the password.
- Shortcuts that the system keeps for itself, such as Command-Tab or the Windows key, stay on your side.
- Some versions of Windows need the HEVC or AV1 Video Extension from the Microsoft Store.
- Without "Share in the background", nobody can visit after a restart until someone has signed in and
  started BloodDesk. On a Mac someone always has to sign in first.
- It cannot press Ctrl+Alt+Del, which some companies ask for at sign-in.
- The first start on Windows brings up a firewall question. Until an administrator allows BloodDesk on
  private networks, nobody can find or reach that computer. Home says so, and "Allow" there opens the
  firewall for this program on private networks.
- Until "Administrator prompts" is on, a visitor cannot answer the prompt that turns it on. Someone has to
  do that at the computer, or with another remote desktop that runs as a service.
