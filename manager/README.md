# manager/

The LordBridge Manager: a LordOS app (React on LordOS's runtime, imports only `@lordos/sdk`) that lists Android and
Windows apps, their engine, version, permissions and logs. It calls only the closed `lord.bridge.*` / `lord.android.*`
families, so it is built after those hooks are approved (docs/PHASES.md).
