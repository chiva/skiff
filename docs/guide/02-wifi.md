# 2. Wi-Fi

The PSP's Wi-Fi was designed in 2004. Modern routers have dropped some of what it needs, so the
most common reason a PSP "can't connect" is a router setting, not the PSP.

## What the PSP can and cannot do

| | PSP |
|---|---|
| Band | 2.4 GHz only (no 5 GHz) |
| Standard | 802.11b only |
| Original firmware or WPA2 mod off | Open, WEP, WPA-PSK (TKIP and AES on later firmware) |
| ARK with the WPA2 mod on | WPA2 Personal, including WPA2-only networks on compatible routers |
| WPA3 | ❌ |
| Captive portals (hotel / café login pages) | ❌ |

## The recommended setup: a dedicated network for old devices

Create a separate Wi-Fi network just for the PSP (and other old gadgets). Most routers call it a
**guest network** or **IoT network**. Set it to:

- **Band:** 2.4 GHz.
- **Security with the mod on:** Try **WPA2 Personal** first. ARK-5's
  [WPA2 Support](https://github.com/PSP-Arkfive/ARK-5/wiki/Custom-Firmware-Settings#wpa2-support)
  replaces WPA1 with WPA2. Compatibility varies by router.
- **Security with the mod off:** Use **WPA/WPA2 Personal** (mixed mode) on the dedicated
  network so the PSP can connect using WPA. Keep your main network's security settings intact.
- **802.11 mode:** a mode that includes **b** (e.g. "b/g/n mixed"). Some routers hide this under
  "legacy rates" or "allow 802.11b".
- **Password:** long and random. Older security is weaker, so a strong password matters more here.

Skiff has been tested on a PSP-1000 with ARK-5 and the mod enabled using a 2.4 GHz phone
hotspot reported as WPA2. The PSP needed several attempts to connect.

### Extra safety (optional, for people with a capable router)

If your router supports VLANs or firewall rules, allow the PSP's network to reach **only your RomM
server** and the internet, nothing else on your home network.

## Connect the PSP

For a WPA2-only network, enable ARK's WPA2 mod first.

1. Settings → Network Settings → Infrastructure Mode → New Connection.
2. Scan and choose your network. Select the security option for your network and enter the
   password.
3. Leave address settings on "Easy" unless you know you need otherwise.
4. Run **Test Connection** at the end.

✅ **Check:** the test shows an IP address and "Internet Connection: Succeeded". If RomM is on your
home network only, "Internet Connection: Failed" is fine as long as you get an IP address.

## Can't connect?

| Symptom | Likely cause | What to try |
|---|---|---|
| Network not in the scan list | 5 GHz only, or hidden network | Enable 2.4 GHz; type the name manually |
| "Connection timed out" during test | Router refuses 802.11b | Enable 802.11b / legacy rates |
| "The access point cannot be found" or auth failure | Security setting mismatch or incompatible router | For WPA2 Personal, check that the mod is on. If the router still refuses the PSP, try another access point or use a dedicated mixed-mode network with the mod off. WPA3 is unsupported. |
| Worked yesterday, not today | Router firmware update reset the mode | Re-check the three settings above |
| Phone hotspot not working | Most phones offer WPA2/WPA3 only, some on 5 GHz | Use a router guest network instead. With a WPA2 mod, a 2.4 GHz WPA2 hotspot may work |

Next: [Install Skiff](03-install-skiff.md)
