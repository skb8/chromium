# Local CDP on Android

In Chromium, open **Settings → Developer options → Local Chrome DevTools
Protocol**. If Developer options is hidden, tap the Chromium version repeatedly
in **Settings → About Chromium**. Turn on **Enable local CDP server** and wait
for **Listening**. The server is off by default. It binds to IPv4 loopback on
port `9222` by default, and **Port** accepts values from `1024` to `65535`.
Changes take effect in the running browser. Changing the port or token also
disconnects existing clients.

Use a native HTTP or WebSocket client on the same Android device, such as a
client running in Termux. Connections through this endpoint require neither ADB
nor root. While the TCP endpoint is enabled, local apps can control the browser
and access debuggable tabs if they can connect. Turn on **Require token** to
restrict access, then tap **Copy CDP token**. Toggling **Require token** off and
back on generates a fresh token. Browser-originated requests are rejected.

## Connect

Set `CDP_TOKEN` in the client environment when token authentication is enabled.
Replace `9222` in the examples if you change the port.

```bash
curl -fsS -H "Authorization: Bearer $CDP_TOKEN" \
  http://127.0.0.1:9222/json/version
```

When using token authentication, `/json/version`, `/json/list` and the WebSocket
upgrade each require the same `Authorization` header. The discovery response
contains `webSocketDebuggerUrl` without the token. To check enforcement, repeat
the request without the header and expect HTTP `401`.

### Playwright

```js
import { chromium } from 'playwright';

const token = process.env.CDP_TOKEN;
const headers = token ? { Authorization: `Bearer ${token}` } : {};
const browser = await chromium.connectOverCDP('http://127.0.0.1:9222', { headers });
console.log(await browser.contexts()[0].pages()[0]?.title());
await browser.close();
```

### Puppeteer

```js
import puppeteer from 'puppeteer-core';

const token = process.env.CDP_TOKEN;
const headers = token ? { Authorization: `Bearer ${token}` } : {};
const response = await fetch('http://127.0.0.1:9222/json/version', { headers });
if (!response.ok) throw new Error(`DevTools discovery failed: ${response.status}`);
const { webSocketDebuggerUrl } = await response.json();
const browser = await puppeteer.connect({ browserWSEndpoint: webSocketDebuggerUrl, headers });
console.log((await browser.pages()).length);
browser.disconnect();
```

## Build the APK in GitHub Actions

The **Build Android Chromium APK** workflow builds the `arm64` Chromium APK and
uploads `ChromePublic.apk` as the `Chromium-Android-arm64` artifact. It uses
the [Chromium Android build instructions](android_build_instructions.md).

Pushes to `android-local-cdp` trigger this workflow on a GitHub-hosted
`ubuntu-24.04` runner. The workflow clears unused tools from the runner image,
uses Chromium's smaller dependency checkout, and reports available disk space.
Download the APK from **Artifacts** on a successful run. Once the workflow is
on the default branch, it is also available through **Run workflow** in the
Actions tab.

For a local shallow checkout, use `git clone --depth=32` so Chromium can
find an upstream commit with a `Change-Id` and generate its build timestamp.
If the checkout was created with `--depth=1`, run
`git fetch --deepen=32 origin android-local-cdp` before `gclient runhooks`.
