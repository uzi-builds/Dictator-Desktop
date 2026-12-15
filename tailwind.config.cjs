module.exports = {
  content: { relative: true, files: ['./web/index.html', './web/desktop-features.js','./web/workbench.js','./web/obsidian-prism.html','./web/splash.html','./web/ultracode.html'] },
  safelist: [{ pattern: /^(bg|text|border)-(sky|emerald|amber|rose|violet|zinc|white|black)(-\d+)?(\/\d+)?$/ }],
  theme: { extend: {} }, plugins: []
};
