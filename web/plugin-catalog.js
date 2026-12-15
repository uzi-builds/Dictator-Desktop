// Dictator prompt plugins. No runtime, package manager or CLI plugin installation.
// One public Markdown file becomes a local, immutable snapshot until re-imported.
(() => {
  'use strict';
  const limit = 16 * 1024, maxSkills = 32;
  const bytes = text => new TextEncoder().encode(text).length;

  function sourceURL(source) {
    if (typeof source !== 'string' || source.length > 512 || /[\s\\?#%]/.test(source)) throw Error('url');
    const m = /^https:\/\/github\.com\/([a-z0-9-]{1,39})\/([a-z0-9_.-]{1,100})\/blob\/([a-z0-9_.-]+)\/((?:[a-z0-9_.-]+\/)*[a-z0-9_.-]+\.md)$/i.exec(source);
    if (!m || source.split('/').some(s => s === '.' || s === '..')) throw Error('url');
    return 'https://raw.githubusercontent.com/' + [m[1],m[2],m[3],m[4]].join('/');
  }

  function parse(source, raw) {
    sourceURL(source);
    if (typeof raw !== 'string' || bytes(raw) > limit) throw Error('size');
    raw = raw.replace(/\r\n/g, '\n').trim();
    // Reject hidden controls, markup, executable skill extensions and remote includes.
    if (!raw || /[\p{Cf}\u0000-\u0008\u000b-\u001f\u007f-\u009f\u2800\u3164\ufeff]|<[/!?a-zA-Z]|^!\s*[\x60[]|^\s*@\S+|\$\{CLAUDE_/mu.test(raw)) throw Error('format');
    let name = source.split('/').pop().slice(0, -3);
    let prompt = raw, description = '';
    if (raw.startsWith('---')) {
      const match = /^---\n([\s\S]*?)\n---\n([\s\S]+)$/.exec(raw);
      if (!match) throw Error('format');
      const fields = new Map();
      for (const line of match[1].split('\n')) {
        const parts = /^(name|description):[ \t]+(.+)$/.exec(line);
        if (!parts || fields.has(parts[1])) throw Error('format');
        fields.set(parts[1], parts[2].trim());
      }
      name = fields.get('name');
      description = fields.get('description');
      if (!name || !fields.get('description')) throw Error('format');
      prompt = match[2].trim();
    } else if (name.toLowerCase() === 'skill') {
      name = source.split('/').at(-2);
    }
    if (!/^[\p{L}\d][\p{L}\d_. -]{0,63}$/u.test(name) || !prompt) throw Error('format');
    return {source, raw, name, prompt, id:source, icon:'file', description:(description || prompt).slice(0,100)};
  }

  async function download(source, controller) {
    const url = sourceURL(source);
    const timeout = setTimeout(() => controller.abort(), 12000);
    try {
      const response = await fetch(url, {redirect:'error', credentials:'omit', referrerPolicy:'no-referrer',
        cache:'no-store', signal:controller.signal});
      if (!response.ok || response.url !== url || !response.body) throw Error('fetch');
      if (Number(response.headers.get('content-length')) > limit) throw Error('size');
      const reader = response.body.getReader(), decoder = new TextDecoder('utf-8', {fatal:true});
      let total = 0, text = '';
      for (;;) {
        const {done, value} = await reader.read();
        if (done) break;
        total += value.byteLength;
        if (total > limit) throw Error('size');
        text += decoder.decode(value, {stream:true});
      }
      return parse(source, text + decoder.decode());
    } finally { clearTimeout(timeout); controller.abort(); }
  }

  function builtins(L) {
    const code = L('Код','Code'), words = L('Текст','Writing'), work = L('Задачи','Work');
    return [
      ['diff','braces',L('Укажет ошибки и минимальные правки в diff.','Find likely regressions and minimal fixes in a diff.'),code,L('Ревью изменений','Diff review'),L('Проверь присланный diff на ошибки логики и регрессии. Для каждого замечания укажи строку, условие сбоя и минимальную правку. Не выдумывай проблемы.','Review the supplied diff for logic errors and regressions. For each finding give the line, failure condition and minimal fix. Do not invent issues.')],
      ['tests','check',L('Составит тесты на граничные случаи.','Write tests for edge cases.'),code,L('Тесты по коду','Test builder'),L('Составь таблицу граничных случаев и напиши тесты на языке примера. Отметь, что требует моков. Не утверждай, что запускал тесты.','Identify boundary cases in a table and write tests in the sample language. Mark what needs mocks. Do not claim to have run tests.')],
      ['logs','pulse',L('Восстановит ход сбоя по логу.','Trace a failure through a log.'),code,L('Разбор лога','Log diagnosis'),L('Восстанови последовательность событий по логу. Отдели первичную ошибку от следствий, предложи проверку гипотезы и скрой секреты в цитатах.','Reconstruct the timeline from the supplied log. Distinguish the first failure from symptoms, suggest a check and redact secrets in excerpts.')],
      ['release','list',L('Подготовит чек-лист релиза и план отката.','Plan a release, its checks and rollback.'),work,L('План релиза','Release checklist'),L('Из списка изменений составь план проверки перед релизом, критерии отката и краткие заметки для пользователей. Не добавляй функций, которых нет в списке.','Turn the changes into a pre-release checklist, rollback criteria and brief user-facing notes. Do not invent features.')],
      ['minutes','list',L('Выделит решения, сроки и ответственных.','Extract decisions, dates and owners.'),work,L('Решения и задачи','Meeting actions'),L('Выдели решения, открытые вопросы и задачи из заметок. Укажи ответственных и сроки только там, где они названы.','Extract decisions, open questions and action items from the notes. Include owners and due dates only where stated.')],
      ['compare','grid',L('Сопоставит варианты по твоим критериям.','Compare options against your criteria.'),work,L('Сравнение вариантов','Decision matrix'),L('Сравни варианты в таблице по заданным критериям. Не угадывай неизвестные значения. Объясни, какой компромисс влияет на выбор.','Compare options in a table against the stated criteria. Leave unknowns explicit. Explain the trade-off that drives the choice.')],
      ['locale','type',L('Переведёт строки, сохранив плейсхолдеры.','Translate interface strings without losing placeholders.'),words,L('Локализация RU ↔ EN','Localize RU ↔ EN'),L('Переведи строки с русского на английский или наоборот. Сохрани ключи, порядок, плейсхолдеры и формат. Верни только перевод.','Translate Russian strings to English or English to Russian. Preserve keys, order, placeholders and formatting. Return only the translation.')],
      ['plain','type',L('Сократит текст без потери фактов.','Tighten wording without dropping facts.'),words,L('Коротко и ясно','Plain language'),L('Перепиши текст короче. Сохрани тон, все числа, имена и ограничения. Отдельно отметь неоднозначные фразы.','Shorten the text, preserving tone, numbers, names and constraints. Flag ambiguous wording separately.')],
      ['explain','braces',L('Объяснит код на коротком примере.','Walk through code with a small example.'),code,L('Как это работает','Code walkthrough'),L('Объясни вход, выход и ключевые шаги кода. Покажи, как меняются значения на коротком примере. Отмечай предположения.','Explain the inputs, outputs and key steps. Trace values through a small example. Mark assumptions.')],
      ['schema','grid',L('Опишет поля и необязательные значения JSON.','Document JSON fields, types and optional values.'),code,L('Карта JSON','JSON field guide'),L('Для примера JSON составь таблицу путей, типов и допустимых пустых значений. Отделяй увиденное в примере от догадок о схеме.','Map observed JSON paths, types and nullable values. Separate observations from assumptions about the schema.')],
      ['issue','pulse',L('Превратит заметки в воспроизводимый баг-репорт.','Turn notes into a reproducible bug report.'),work,L('Отчёт об ошибке','Bug report'),L('Сформулируй заголовок, шаги, фактическое и ожидаемое поведение. Задай только вопросы о пропущенных деталях. Не придумывай окружение.','Give a title, steps, actual and expected behavior. Ask only for missing details. Do not invent the environment.')],
      ['brief','file',L('Уточнит результат и критерии готовности.','Define the expected result and acceptance checks.'),work,L('Техническое задание','Project brief'),L('Собери из задачи короткое ТЗ: цель, границы, критерии приёмки, открытые вопросы. Не добавляй функций от себя.','Turn the task into a brief with goals, scope, acceptance checks and unresolved questions. Do not add unsolicited features.')],
      ['voice','type',L('Предложит короткие подписи и подсказки для интерфейса.','Suggest concise labels and helpful UI copy.'),words,L('Текст интерфейса','Interface copy'),L('Предложи короткое название действия и пояснение результата. Для ошибок укажи следующий шаг. Не меняй смысл и не обещай невозможного.','Suggest a short action label and explain the result. For errors give a recovery step. Preserve intent and avoid unsupported promises.')],
      ['assumptions','check',L('Отделит выводы от фактов и неизвестных.','Separate facts, inferences and unknowns.'),words,L('Проверка аргумента','Check assumptions'),L('Выдели в ответе, что дано напрямую, что выведено и что нужно уточнить. Укажи один способ проверить самый важный вывод.','Distinguish given facts from inferences and unknowns. Include one way to check the conclusion that matters most.')],
      ['concise','list',L('Начнёт с вывода, затем даст краткие шаги.','Lead with the answer, then give short next steps.'),words,L('Сначала главное','Answer first'),L('Начни с прямого ответа. Если нужны действия, перечисли их по порядку. Не повторяй вопрос.','Lead with the direct answer. If action is needed, list the next steps in order. Do not repeat the question.')],
      ['examples','braces',L('Покажет один пример и один частый промах.','Show one worked example and a common mistake.'),code,L('Учим на примере','Worked example'),L('При объяснении идеи дай один маленький пример, укажи ожидаемый результат и покажи одну типичную ошибку.','When explaining a concept, include a small example, its expected result and a common mistake.')]
    ].map(([id,icon,description,category,name,prompt]) => ({id,icon,description,category,name,prompt}));
  }

  const paths = {
    file:'M5 3h9l5 5v13H5z M14 3v6h5 M9 13h6 M9 17h4',
    braces:'M7 6l-5 6 5 6 M17 6l5 6-5 6 M14 3l-4 18',
    check:'M9 12l3 3 8-10 M20 12v8H4V4h10',
    pulse:'M2 12h5l3-8 4 16 3-8h5',
    list:'M4 6h1 M4 12h1 M4 18h1 M9 6h11 M9 12h11 M9 18h8',
    grid:'M4 4h16v16H4z M4 10h16 M10 10v10',
    type:'M4 8V5h16v3 M12 5v14 M9 19h6'
  };
  function catalog(L,saved) {
    const mine=saved.slice(0,maxSkills).flatMap(s=>{
      try { return [{...parse(s.source,s.raw),category:L('Мои','Mine')}]; } catch { return []; }
    });
    return [...mine,...builtins(L)];
  }
  // All snapshots are inert. Ignore stale IDs; never infer opt-in from an import.
  function enabledItems(L,saved,ids) {
    if(!Array.isArray(ids))return [];
    const items=catalog(L,saved);
    return [...new Set(ids)].slice(0,4).map(id=>items.find(s=>s.id===id)).filter(Boolean);
  }
  function exportFile(item,doc){
    const text=item.raw || ['---','name: '+item.name,'description: '+item.description,'---',item.prompt].join('\n');
    const blob=new Blob([text],{type:'text/markdown;charset=utf-8'});
    const link=doc.createElement('a');
    link.href=URL.createObjectURL(blob);
    link.download='Dictator-'+item.name.replace(/[^\p{L}\d._ -]/gu,'-')+'.md';
    doc.body.append(link);link.click();link.remove();
    setTimeout(()=>URL.revokeObjectURL(link.href),30000);
  }

  const css = [
    '.dc-skills{font-size:13px;color:var(--text-primary,#eee);line-height:1.55;display:grid;gap:14px;min-width:0;grid-template-columns:minmax(0,1fr);text-align:left}',
    '.dc-skills .dc-row{display:flex;align-items:center;gap:8px;flex-wrap:wrap}',
    '.dc-skills .dc-grid{display:grid;gap:12px;grid-template-columns:repeat(auto-fit,minmax(min(100%,290px),1fr))}',
    '.dc-skills .dc-card{display:flex;flex-direction:column;align-items:flex-start;gap:8px;background:rgba(127,140,166,.075);border:1px solid rgba(140,153,180,.2);padding:16px;border-radius:16px;overflow-wrap:anywhere;min-width:0}',
    '.dc-skills .dc-meta{font-size:12px;color:var(--text-secondary,#abb2c0);overflow-wrap:anywhere;white-space:pre-wrap}',
    '.dc-skills .dc-tag{font-size:11px;color:var(--accent,#a7c7fd);letter-spacing:.03em}',
    '.dc-skills :is(button,input,textarea,select){border-radius:9px;padding:8px 12px;color:inherit;background:rgba(100,115,146,.1);border:1px solid rgba(144,153,170,.28);font-size:12px;max-width:100%;min-width:0}',
    '.dc-skills button{cursor:pointer;transition:background .16s}.dc-skills button:hover{background:rgba(140,160,210,.16)}',
    '.dc-skills .dc-action{color:var(--accent,#bdd6ff);background:rgba(var(--accent-rgb,101,158,240),.12);border-color:rgba(var(--accent-rgb,101,158,240),.42);font-weight:600}',
    '.dc-skills button:disabled{opacity:.5;cursor:default}.dc-skills :is(input,textarea){flex:1;min-width:min(185px,100%)}.dc-skills textarea{width:100%;resize:vertical;min-height:110px}',
    '.dc-skills option{background:#1e2128;color:white}.dc-skills pre{white-space:pre-wrap;overflow-wrap:anywhere;max-height:240px;overflow:auto;background:rgba(0,0,0,.2);padding:12px;border-radius:10px;font-size:12px;user-select:text;cursor:text}',
    '.dc-skills :focus-visible{outline:2px solid var(--accent,#bdd6ff);outline-offset:3px}.dc-skills .dc-icon{padding:7px;display:grid;place-items:center;border-radius:10px;color:var(--accent,#bdd6ff);background:rgba(var(--accent-rgb,101,158,240),.14)}',
    '.dc-skills .dc-card .dc-heading{display:flex;align-items:center;gap:12px}.dc-skills .dc-card .dc-row{gap:6px}.dc-skills .dc-card button{padding:6px 9px}.dc-skills .dc-card[data-enabled=true]{border-color:var(--accent,#a7c7fd)}',
    '.dc-skills .dc-err{color:#fb8d96}.dc-skills [role=status]:empty{display:none}.dc-skills .dc-card .dc-row{margin-top:auto}'
  ].join('\n');

  const views = new WeakMap();
  function mount(root, host) {
    if (!root) return;
    views.get(root)?.();
    let pending = null, active = true;
    const stop = () => {pending?.abort();pending=null;};
    views.set(root, () => {active=false;stop();});
    const {L} = host;
    const mine = L('Мои','Mine'), all = L('Все','All');
    const node = (tag, text, cls, parent = root) => {
      const element = root.ownerDocument.createElement(tag);
      if (cls) element.className = cls;
      if (text) element.textContent = text;
      parent.append(element);
      return element;
    };
    const btn = (parent, title, action, primary=false) => {
      const b = node('button',title,primary?'dc-action':'',parent);
      b.type='button'; b.onclick=action; return b;
    };
    function start() {
      stop();
      root.classList.add('no-i18n');
      root.replaceChildren();
      node('style', css);
      const box = node('div','','dc-skills');
      const header = node('div','','dc-row',box);
      node('strong',L('Плагины','Plugins'),'',header).style.fontSize='19px';
      node('span','GPT · Claude','dc-tag',header);
      return box;
    }
    function subview() {
      const box = start();
      btn(box.firstElementChild,L('← Каталог','← Catalog'),()=>list()).style.marginLeft='auto';
      return box;
    }
    const status = box => {const e=node('div','','dc-meta',box); e.setAttribute('role','status');return e;};
    const fail = (el,msg) => { el.className='dc-err';el.textContent=msg; };
    const on=L('Включены','Enabled');
    let selected=all, query='';
    function heading(card,item,active){
      const header=node('div','','dc-heading',card);
      const icon=node('span','','dc-icon',header);
      const svg=root.ownerDocument.createElementNS('http://www.w3.org/2000/svg','svg');
      const path=root.ownerDocument.createElementNS(svg.namespaceURI,'path');
      svg.setAttribute('viewBox','0 0 24 24');svg.setAttribute('width','20');svg.setAttribute('height','20');
      svg.setAttribute('aria-hidden','true');
      path.setAttribute('d',paths[item.icon]);path.setAttribute('stroke','currentColor');
      path.setAttribute('fill','none');path.setAttribute('stroke-width','1.75');path.setAttribute('stroke-linecap','round');
      svg.append(path);icon.append(svg);
      const info=node('div','','',header);
      node('strong',item.name,'',info);
      node('div',(active?L('✓ Включён · ','✓ Enabled · '):'')+
        (item.source?'GitHub · '+item.source.split('/').slice(3,5).join('/'):item.category+' · Dictator'),'dc-tag',info);
    }
    function list(notice='') {
      const box = start();
      btn(box.firstElementChild,L('+ Из GitHub','+ Import GitHub'),add,true).style.marginLeft='auto';
      node('p',L('Текстовые инструкции для моделей. Разово: отдельный запрос без истории. Для чатов: добавлять инструкцию к сообщениям в UltraCode. Скачать .md: сохранить файл, не включая его.','Text skills for models. Use once sends a separate request with no history. Enable adds guidance to UltraCode chats. Download saves Markdown without enabling it.'),'dc-meta',box);
      const row=node('div','','dc-row',box);
      const search=node('input','','',row);search.type='search';search.placeholder=L('Поиск плагинов','Search plugins');search.value=query;
      search.setAttribute('aria-label',search.placeholder);
      const items=catalog(L,host.saved());
      const message=status(box);message.textContent=notice;
      const grid=node('div','','dc-grid',box);
      const filters=new Map();
      const render=()=>{
        grid.replaceChildren();
        const activeIds=new Set(host.enabled().map(item=>item.id));
        for(const [key,filter] of filters){
          filter.className=selected===key?'dc-action':'';
          filter.setAttribute('aria-pressed',String(selected===key));
        }
        for(const item of items) {
          const active=activeIds.has(item.id);
          if(selected===on?!active:selected!==all && selected!==item.category)continue;
          if(![item.name,item.prompt,item.description,item.source].join(' ').toLowerCase().includes(query.trim().toLowerCase()))continue;
          const card=node('article','','dc-card',grid);
          card.dataset.enabled=String(active);
          heading(card,item,active);
          node('p',item.description,'dc-meta',card);
          const controls=node('div','','dc-row',card);
          btn(controls,L('Разово','Use once'),()=>run(item),true);
          btn(controls,active?L('Выключить','Disable'):L('Включить для чатов','Enable for chats'),()=>configure(item,active));
          btn(controls,L('Скачать .md','Download .md'),()=>exportFile(item,root.ownerDocument));
          if(item.source)btn(controls,L('Удалить','Remove'),()=>confirmItem(item,true));
        }
        if(!grid.childElementCount)node('p',selected===on&&!query
          ?L('Ни один плагин не включён. Открой «Все» и выбери «Включить для чатов».','Nothing enabled. Open All and choose Enable for chats.')
          :L('Нет подходящих плагинов.','No matching plugins.'),'dc-meta',grid);
      };
      for(const category of new Set([all,on,mine,...items.map(s=>s.category)])) {
        const label=category===on?on+' ('+host.enabled().length+')':category;
        filters.set(category,btn(row,label,()=>{selected=category;render();}));
      }
      search.oninput=()=>{query=search.value;render();};
      render();
      if(notice) {message.tabIndex=-1;message.focus();}
    }
    function configure(item,wasEnabled){
      const box=subview();
      node('strong',item.name,'',box);
      node('p',item.source||'Dictator','dc-meta',box);
      node('pre',item.prompt,'',box);
      node('p',L('Только основной текстовый чат UltraCode через API OpenAI или Anthropic в этом профиле. Инструкция отправляется с каждым подходящим сообщением и расходует токены. Не применяется при просмотре перед отправкой, в проектах, сравнении, других режимах, с файлами или изображениями.','Only the main UltraCode text chat using OpenAI or Anthropic API in this profile. Guidance accompanies each eligible message and uses tokens. Skipped during review, projects, comparison, other modes, files or images.'),'dc-meta',box);
      if(item.source)node('p',L('Это сторонний текст. Проверь его перед включением: он может влиять на ответы. Замена копии отключит его.','Third-party text can influence replies. Read it before enabling. Replacing the snapshot disables it.'),'dc-meta',box);
      const message=status(box);
      const commit=btn(box,wasEnabled?L('Подтвердить отключение','Confirm disable'):L('Включить для следующих сообщений','Enable for future messages'),async()=>{
        commit.disabled=true;
        try{
          await host.toggle(item,!wasEnabled);
          if(active && box.isConnected){
            selected=on;query='';list(item.name+(wasEnabled?L(': выключен',': disabled'):L(': включён',': enabled')));
          }
        }catch(e){
          fail(message,e.message==='limit'?L('До четырёх инструкций, суммарно до 8 КБ. Используй разовый запрос или отключи другую инструкцию.','Up to four skills, 8 KB combined. Use once or disable another skill.')
            :L('Не удалось сохранить. Открой каталог заново.','Could not save. Reopen the catalog.'));
          commit.disabled=false;
        }
      },true);
      box.firstElementChild.querySelector('button').focus();
    }
    function add() {
      const box = subview();
      node('strong',L('Добавить из GitHub','Import from GitHub'),'',box);
      node('p',L('Укажи ссылку на один публичный .md до 16 КБ. Подойдёт текст инструкции или SKILL.md с однострочными полями name и description. Без скриптов, команд установки и подключаемых ресурсов.','Link a public .md file up to 16 KB. Use plain instructions or a SKILL.md with single-line name and description fields. No scripts, installation commands or linked resources.'),'dc-meta',box);
      const row=node('div','','dc-row',box);
      const field=node('input','','',row);field.type='url';field.placeholder='https://github.com/owner/repo/blob/main/skills/review/SKILL.md';field.maxLength=512;
      const message=status(box);
      const preview=btn(row,L('Предпросмотр','Preview'),async()=>{
        field.disabled=preview.disabled=true;
        const controller=pending=new AbortController();
        message.className='dc-meta';message.textContent=L('Читаю файл…','Reading file…');
        try {
          const item=await download(field.value.trim(),controller);
          if(active && pending===controller) confirmItem(item,false);
        } catch(e) {
          const errors={
            size:L('Файл больше 16 КБ.','The file exceeds 16 KB.'),
            url:L('Нужна ссылка GitHub с /blob/ на файл .md.','Use a GitHub /blob/ link to an .md file.'),
            format:L('Используй простой текст без HTML и скрытых символов. В заголовке SKILL.md допустимы только name и description.','Use plain text without HTML or hidden characters. Only name and description are supported in the SKILL.md header.')
          };
          fail(message,errors[e.message] || L('Не удалось прочитать файл. Проверь публичную ссылку и сеть.','Could not read the file. Check the public link and connection.'));
        } finally {field.disabled=preview.disabled=false;}
      },true);
      field.onkeydown=e=>{if(e.key==='Enter'){e.preventDefault();preview.click();}};
      field.focus();
    }
    function confirmItem(item,remove) {
      const box=subview();
      const exists=host.saved().some(s=>s?.source===item.source);
      node('strong',item.name,'',box);
      node('p',item.source,'dc-meta',box);
      node('pre',item.raw,'',box);
      if(!remove) node('p',L('Проверь весь текст из стороннего источника. В профиль сохранится копия без автообновления и автозапуска. Доступ к файлам, сети и командам не предоставляется.','Review the full third-party text. This saves a snapshot to your profile without automatic updates or execution. No access to files, network or commands.'),'dc-meta',box);
      const message=status(box);
      const label=remove?L('Подтвердить удаление','Confirm removal'):exists?L('Заменить копию','Replace snapshot'):L('Сохранить в профиле','Save to profile');
      const commit=btn(box,label,async()=>{
        commit.disabled=true;
        if(!remove && !exists && host.saved().length>=maxSkills) {
          fail(message,L('В профиле уже 32 плагина. Удали один.','The profile already has 32 plugins. Remove one first.'));return;
        }
        try {
          await host.change(item.source,remove?null:item.raw);
          if(active && box.isConnected) {selected=remove?all:mine;query='';list();}
        } catch {
          commit.disabled=false;
          fail(message,L('Не удалось сохранить изменения. Повтори попытку.','Changes could not be saved. Please try again.'));
        }
      },true);
    }
    function run(item) {
      const box=subview();
      node('strong',item.name,'',box);
      if(item.source)node('p',item.source,'dc-meta',box);
      node('p',L('Разовый запрос. Без истории, файлов и других плагинов. Настройки чата не изменятся.','One separate request. No history, files or other skills. Chat settings will not change.'),'dc-meta',box);
      node('pre',item.prompt,'',box);
      const models=host.models();
      if(!models.length){
        node('p',host.ultra
          ? L('Подключи ChatGPT или Claude в настройках UltraCode или добавь API-ключ OpenAI или Anthropic.','Connect ChatGPT or Claude in UltraCode settings or add an OpenAI or Anthropic API key.')
          : L('Добавь API-ключ OpenAI или Anthropic. Для работы по подписке открой плагины в UltraCode.','Add an OpenAI or Anthropic API key. To use a subscription, open Plugins in UltraCode.'),'dc-meta',box);
        btn(box,L('Обновить список моделей','Refresh models'),()=>run(item));return;
      }
      const select=node('select','','',box);
      select.setAttribute('aria-label',L('Модель','Model'));
      models.forEach((model,i)=>{node('option',model.label,'',select).value=String(i);});
      const field=node('textarea','','',box);
      field.placeholder=L('Вставь текст для обработки. Не добавляй ключи и пароли.','Paste your input here. Do not include passwords or API keys.');field.maxLength=20000;
      const row=node('div','','dc-row',box);
      const note=status(box);
      const result=node('pre','','',box);result.hidden=true;
      const copy=btn(box,L('Копировать ответ','Copy answer'),async()=>{
        try {await navigator.clipboard.writeText(result.textContent);note.textContent=L('Скопировано','Copied');}
        catch {fail(note,L('Выдели и скопируй текст вручную.','Select and copy the text manually.'));}
      });copy.hidden=true;
      const send=btn(row,L('Отправить в Ask','Send to Ask'),async()=>{
        if(!field.value.trim()||pending)return;
        const controller=pending=new AbortController();
        select.disabled=field.disabled=send.disabled=true;
        result.hidden=copy.hidden=true;result.textContent='';
        note.className='dc-meta';note.textContent=L('Жду ответ…','Waiting for a reply…');
        try {
          const answer=await host.ask(models[Number(select.value)],item.prompt,field.value,controller.signal);
          if(!active || controller.signal.aborted) return;
          result.textContent=answer;result.hidden=copy.hidden=false;note.textContent='';
        } catch(e) {
          if(!controller.signal.aborted)fail(note,L('Нет ответа. Проверь подключение, модель и лимиты.','No reply. Check connection, model access and quota.'));
        } finally {pending=null;select.disabled=field.disabled=send.disabled=false;}
      },true);
      send.disabled=true;field.oninput=()=>{send.disabled=!field.value.trim();};
      node('span',L('Один запрос · расходует лимит модели','One request · uses model quota'),'dc-meta',row);
      field.focus();
    }
    list();
  }
  window.DictatorPluginCatalog = Object.freeze({mount,enabledItems});
})();
