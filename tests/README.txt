Dictator 0.1 regression checks

Requirements: Windows, Visual Studio C++ Build Tools, Node.js, Google Chrome.

npm ci
npm run build:styles
npm run test:ui
npm run test:prism
npm run test:native
npm run test:plugin-cli

UI tests run in a separate headless browser with synthetic accounts, keys,
chats and API responses. They do not read or change the user's Dictator state.
test:prism additionally checks the launch splash, the Obsidian Prism
full-interface switch, its state persistence and the return-to-Dictator button.
Fixtures in fixtures/ are public GitHub catalog snapshots, fetched 2026-12-10.
Native tests use tests/results/native-test-data, never %APPDATA%/Dictator.
The plugin CLI fixture verifies argument handling, failure rollback and config
updates without installing third-party code or touching the live OpenCode service.
test:plugin-cli additionally invokes the real bundled OpenCode CLI against a
temporary local npm registry containing a harmless test package. Its config,
database, package cache and working directory stay under tests/results.

Real subscription sign-in requires completing the provider's browser OAuth flow.
It is not automated against personal accounts by this test suite.

Subscription tests use a private DPAPI vault under tests/results and a mock HTTP
transport. They test callback state/PKCE, grant exchange, refresh, SSE decoding,
Claude credential import/CLI invocation, OpenCode auth synchronization and logout.
They never read the real .claude credential file or authorize personal accounts.
