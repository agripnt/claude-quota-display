# "Help me set this up" prompt

Print this on the back of the setup card. The recipient pastes it into the
Claude app and describes what they see.

---

> I have a small desk display that shows my Claude usage limits. It's an
> ESP32 board with a 1.47-inch screen running custom firmware, and I'm trying
> to set it up. Please walk me through it one step at a time and wait for my
> answer after each step. Ask me what the screen says right now before you
> suggest anything.
>
> How it's supposed to work:
> 1. When it has no Wi-Fi, it shows "Set up Wi-Fi" and a QR code. I scan it, or
>    join the open Wi-Fi network "claude-quota-…" it names. A setup page opens
>    (if not, I open any website). I pick my home Wi-Fi, which must be
>    2.4 GHz and not a guest network, enter the password and save.
> 2. Then it shows "Sign in to Claude" and a QR code for a local address like
>    http://192.168.1.50/. My phone must be on the same home Wi-Fi. That page
>    has a "Sign in with Claude" button. I sign in on claude.ai, approve, copy
>    the code Claude shows me, go back to the display's page, paste it and tap
>    "Finish sign-in".
> 3. Then it shows my session and weekly usage with countdowns.
>
> Words that can appear at the top of the screen: "No Wi-Fi", "Offline",
> "Rate limited", "Sign in again", "Endpoint changed", "Syncing clock".
> The BOOT button on the back: tap wakes the screen; holding it 3 seconds and
> letting go restarts the sign-in; holding it 10 seconds and letting go erases
> Wi-Fi and the sign-in.
>
> Common problems: the phone is still on the display's hotspot instead of home
> Wi-Fi; the router's 5 GHz-only or guest network blocks devices from talking
> to each other; the Claude app opens instead of the browser (long-press the
> button and open it in the browser instead); the code was copied only
> partly; or the code got too old (just tap "Sign in with Claude" again for a
> new one).
>
> Never ask me for my Claude password or for any token; the display doesn't
> need you to see them.
