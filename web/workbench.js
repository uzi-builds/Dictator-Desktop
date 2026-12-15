/* Persistent right-hand workspace. User content is never translated or inserted as HTML. */
window.DictatorWorkbench=function(api){
  const {state}=api,I=(ru,en)=>state.lang==='ru'?ru:en;
  const errorTranslations={
  'Choose a working folder first':'Сначала выберите рабочую папку',
  'Choose an existing working folder before starting Agent or Terminal':'Перед запуском агента или терминала выберите существующую рабочую папку',
  'Connect Claude Code in subscriptions to install its official runtime first':'Сначала подключите Claude в разделе подписок: Dictator установит официальный Claude Code',
  'Codex CLI installation failed. Check network access to registry.npmjs.org and retry.':'Не удалось установить Codex CLI. Проверьте доступ к registry.npmjs.org и повторите запуск',
  'Could not launch the official runtime':'Не удалось запустить официальный агент',
  'Runtime exited before completing the request. Reconnect the provider or update its CLI.':'Агент завершился до ответа. Переподключите провайдера или обновите CLI',
  'Claude Code did not complete the task. Check the login, limit and action log.':'Claude Code не завершил задачу. Проверьте вход, лимиты и журнал действий',
  'Codex did not complete the turn. Check the account limit and model.':'Codex не завершил запрос. Проверьте лимиты аккаунта и выбранную модель',
  'Agent runtime timed out':'Время ожидания агента истекло',
  'Terminal is not ready':'Терминал ещё не готов','Agent stopped':'Агент остановлен','Runtime input queue is full':'Очередь сообщений агента заполнена','Session input is closed':'Сессия уже закрыта','Could not send session input':'Не удалось отправить данные в сессию','Session not found':'Сессия не найдена',
  'Path leaves the workspace':'Путь выходит за пределы рабочей папки','File exceeds 1 MB':'Размер файла превышает 1 МБ','Could not save file':'Не удалось сохранить файл',
  'Binary files cannot be edited here':'Бинарный файл нельзя редактировать здесь','File is not UTF-8. Open it in an external editor.':'Файл не в UTF-8. Откройте его во внешнем редакторе','No such file or directory':'Файл или папка не найдены','Close an existing runtime tab first':'Сначала закройте одну из работающих вкладок'
};const localError=message=>state.lang==='ru'?(errorTranslations[message]||message):message;
  const tabs=[];let locale=state.lang,activeAgents=0;let active=null,open=false,width=Number(state.workbenchWidth)||460,preferredWidth=width;
  const node=(tag,cls,text)=>{const n=document.createElement(tag);if(cls)n.className=cls;if(text!==undefined)n.textContent=text;return n};
  const request=async(action,body)=>{const r=await fetch('/api/runtime/'+action,{method:body?'POST':'GET',headers:{'Content-Type':'application/json'},...(body?{body:JSON.stringify(body)}:{})});const data=await r.json();if(!data.ok)throw Error(data.error||I('Ошибка среды','Runtime error'));return data};
  const tool=async(name,args={},workspace=root())=>{const r=await fetch('/api/ws/tool',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({...args,tool:name,root:workspace})});const d=await r.json();if(!d.ok)throw Error(d.error||I('Ошибка файла','File operation failed'));return d};
  function root(chat){const project=state.projects.find(p=>p.id===chat?.projectId);if(chat?.useDefaultDirectory||project?.useDefaultDirectory)return '';return chat?.workspace||project?.workspace||state.agentWorkspace||''}
  const accessNames=()=>({ask:I('Спрашивать','Ask first'),auto:I('Автоматически в папке','Auto in folder'),full:I('Полный доступ','Full access')});
  const accessFor=chat=>chat?.accessPolicy||state.agentAccess||'ask';
  const accessButton=node('button','access-policy no-i18n');accessButton.id='computerAccessBtn';accessButton.type='button';accessButton.setAttribute('aria-haspopup','menu');document.getElementById('attachWrap').after(accessButton);
  let accessMenu=null;
  function updateAccess(){accessButton.textContent=(accessFor()==='full'?'⚠ ':'◈ ')+accessNames()[accessFor()];accessButton.title=I('Разрешения и рабочая папка','Permissions and working folder');accessButton.dataset.access=accessFor();}
  function closeAccess(){accessMenu?.remove();accessMenu=null;accessButton.setAttribute('aria-expanded','false');}
  accessButton.onclick=()=>{if(accessMenu){closeAccess();return}const menu=node('div','dict-menu access-menu no-i18n');accessMenu=menu;menu.setAttribute('role','menu');menu.appendChild(node('div','access-heading',I('Доступ модели к компьютеру','Model access to your computer')));
    for(const [value,description]of [['ask',I('Подтверждать запрошенные команды и изменения.','Confirm requested commands and changes.')],['auto',I('Действия в рабочей папке — автоматически; внешние действия — с подтверждением.','Work in the folder automatically; ask for actions outside it.')],['full',I('Без ограничений рабочей папкой и обычных подтверждений.','No workspace restriction or routine approval prompts.')]]){
      const b=button('',()=>{state.agentAccess=value;state.agentTools=true;api.saveAll();updateAccess();closeAccess()},menu);b.setAttribute('role','menuitemradio');b.setAttribute('aria-checked',String(accessFor()===value));b.classList.toggle('danger',value==='full');const label=node('span','',accessNames()[value]);label.appendChild(node('small','muted',description));b.append(label,node('span','',accessFor()===value?'✓':''));
    }
    menu.appendChild(node('hr'));button(I('Профиль пользователя · без выбранной папки','User profile · no selected folder'),()=>{const project=document.body.classList.contains('project-workspace')?state.projects.find(p=>p.id===state.activeProjectId):null;const chat=state.chats.find(c=>c.id===state.activeChatId);if(project){project.workspace='';project.useDefaultDirectory=true;}else if(chat){chat.workspace='';chat.useDefaultDirectory=true;}else state.agentWorkspace='';api.saveAll();closeAccess();},menu).setAttribute('role','menuitem');const folder=button(I('▱ Рабочая папка: ','▱ Working folder: ')+(root(state.chats.find(c=>c.id===state.activeChatId))||I('выбрать','choose')),async()=>{closeAccess();await chooseWorkspace(state.chats.find(c=>c.id===state.activeChatId));},menu);folder.setAttribute('role','menuitem');menu.appendChild(node('small','muted',I('В режиме «Чат» инструменты не используются. «План» не изменяет файлы.','Ask uses no tools. Plan does not modify files.')));document.body.appendChild(menu);accessButton.setAttribute('aria-expanded','true');const box=accessButton.getBoundingClientRect();menu.style.left=Math.max(8,Math.min(box.left,innerWidth-menu.offsetWidth-8))+'px';menu.style.top=Math.max(40,box.top-menu.offsetHeight-8)+'px';menu.querySelector('button')?.focus();};
  document.addEventListener('pointerdown',e=>{if(accessMenu&&!accessMenu.contains(e.target)&&!accessButton.contains(e.target))closeAccess()});document.addEventListener('keydown',e=>{if(e.key==='Escape'&&accessMenu){e.preventDefault();e.stopImmediatePropagation();closeAccess();accessButton.focus()}} ,true);
  let folderSelection=null;
  function chooseWorkspace(chat){if(folderSelection)return folderSelection;folderSelection=chooseWorkspaceNow(chat).finally(()=>folderSelection=null);return folderSelection;}
  async function chooseWorkspaceNow(chat){const before=state.agentWorkspace;const picked=await api.pickAgentWorkspace();if(!picked)return false;const selected=state.agentWorkspace;if(!selected)return false;const project=document.body.classList.contains('project-workspace')?state.projects.find(p=>p.id===state.activeProjectId):null;if(project){project.workspace=selected;project.useDefaultDirectory=false;}else if(chat){chat.workspace=selected;chat.useDefaultDirectory=false;}api.saveAll();updateAccess();return selected!==before||!!selected;}
  async function ensureWorkspace(chat){if(folderSelection)await folderSelection;const value=root(chat);if(!value)return true;const info=await fetch('/api/ws/info?root='+encodeURIComponent(value)).then(r=>r.json());if(!info.ok||!info.exists)throw Error(I('Выбранная папка недоступна. Укажите другую папку в меню доступа.','The selected folder is unavailable. Choose another folder in the access menu.'));return true;}
  updateAccess();

  const style=node('style');style.textContent="\n  .workbench-rail{display:flex;align-items:center;gap:3px;padding:7px;border-bottom:1px solid #71717a33;min-height:38px;overflow-x:auto;flex-shrink:0}.workbench-rail button{border-radius:8px;padding:5px 8px;white-space:nowrap;background:#71717a13}.workbench-rail button[aria-selected=true]{background:#71717a40}.workbench-tab{display:flex;gap:4px;align-items:center}.workbench-tab>button:last-child{padding:3px;color:#a1a1aa}.workbench-content{flex:1;overflow:auto;min-height:0;display:flex;flex-direction:column;padding:12px;gap:10px}.workbench-content button:where(:not(.shared-chat *)),.workbench-content select{padding:7px 9px;border:1px solid #71717a44;border-radius:9px;text-align:left;background:#71717a13;color:inherit}.workbench-content textarea,.workbench-content input{padding:9px;background:#71717a16;color:inherit;border:1px solid #71717a44;border-radius:9px;min-width:0;width:100%}.workbench-content pre{white-space:pre-wrap;overflow-wrap:anywhere;user-select:text;font:12px/1.6 Consolas,monospace}.workbench-messages{flex:1;overflow:auto;display:flex;flex-direction:column;gap:10px;min-height:100px}.workbench-message{border:1px solid #71717a33;border-radius:12px;padding:10px;white-space:pre-wrap;overflow-wrap:anywhere;user-select:text}.workbench-message[data-role=user]{margin-left:20px;background:#71717a14}.workbench-row{display:flex;gap:6px;min-width:0}.workbench-row>*{min-width:0;flex:1}.workbench-output{flex:1;min-height:120px;overflow:auto;background:#0005;border-radius:10px;padding:10px}.workbench-grip{position:absolute;left:0;top:40px;bottom:0;width:6px;cursor:col-resize;touch-action:none;z-index:2}.workbench-busy{font-size:11px;color:#7dd3fc}.workbench-home{display:grid;gap:10px;margin:auto 0}.workbench-home button{padding:12px}.workbench-file-view{display:flex;flex-direction:column;gap:10px;flex:1;min-height:0}.workbench-error{color:#fb7185;white-space:pre-wrap}\n    .access-policy{font-size:10px;padding:4px 8px;border:1px solid #71717a44;border-radius:20px;max-width:180px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;color:inherit;background:#71717a14}.access-policy[data-access=full]{color:#fb923c}.access-heading{padding:6px 8px;color:#a1a1aa}.access-menu{width:min(380px,calc(100vw - 20px));max-width:380px}.access-menu>small{padding:6px;display:block}.access-menu button>span:first-child{flex:1}\n  .permission-card{display:flex!important;flex-direction:column;gap:12px;width:min(600px,calc(100vw - 32px));max-width:100%;max-height:calc(100dvh - 32px);min-width:0;overflow:auto;padding:20px;box-sizing:border-box}.permission-card>*{min-width:0;max-width:100%;flex-shrink:0}.permission-card h2{line-height:1.4}.permission-preview{white-space:pre-wrap!important;overflow-wrap:anywhere;word-break:break-word;overflow:auto;max-height:28vh;border:1px solid #71717a33;background:#0002;border-radius:10px;padding:12px;font:11px/1.6 Consolas,monospace;user-select:text}.permission-details{font-size:11px}.permission-details summary{cursor:pointer;color:#a1a1aa}.permission-path{font-size:11px;overflow-wrap:anywhere}.permission-actions{position:sticky;bottom:-20px;background:inherit;padding-top:8px;display:flex;flex-wrap:wrap;justify-content:flex-end;gap:8px}\n  .workbench-content{padding:12px;overflow:hidden}.workbench-chat{height:100%;min-height:0;display:flex;flex-direction:column;gap:10px}.workbench-chat-picker{font-size:11px;flex-shrink:0}.workbench-chat .workbench-messages{padding:8px 0;min-height:70px}.workbench-chat .workbench-message{background:#101114;border:1px solid #ffffff12;font:13px/1.65 var(--app-font,Inter,system-ui);border-radius:16px;padding:12px 14px;white-space:normal}.workbench-message[data-role=user]{white-space:pre-wrap;background:#1a1b20;border-top-right-radius:4px;align-self:flex-end;max-width:90%}.workbench-message-meta{font-size:10px;color:#8e8e93;display:flex;justify-content:space-between;gap:8px;margin-bottom:8px}.workbench-message-meta button{padding:0;border:0;background:none;font-size:10px}.workbench-message pre{overflow:auto;max-width:100%;white-space:pre-wrap}.workbench-compose{flex-shrink:0;border:1px solid #ffffff20;border-radius:22px;padding:12px;background:linear-gradient(180deg,#202329,#14171c);box-shadow:inset 0 1px #ffffff18}.workbench-compose textarea{border:0;background:transparent;resize:none;max-height:160px;padding:2px;box-shadow:none;font-size:13px}.workbench-controls{display:flex;gap:6px;align-items:center;margin-top:8px}.workbench-controls>*{min-width:0}.workbench-controls select,.workbench-controls input{border:1px solid #71717a44;border-radius:16px;padding:4px 6px;font-size:10px;background:#ffffff09;max-width:42%;height:26px}.workbench-controls .workbench-mode{max-width:85px}.workbench-send{border-radius:50%!important;padding:6px!important;margin-left:auto;flex-shrink:0;width:30px;text-align:center!important}.workbench-stop{font-size:10px;padding:4px!important}.workbench-output{border:1px solid #ffffff0f;color:inherit}.workbench-chat-picker{border-radius:12px!important}.workbench-file-view{overflow:auto}\n  body.theme-light .workbench-message{background:#fff;color:#18181b;border-color:#0002}body.theme-light .workbench-message[data-role=user]{background:#e8ebf0}body.theme-light .workbench-compose{background:linear-gradient(#fff,#f0f2f7);border-color:#0002;color:#18181b}body.theme-light .workbench-controls select,body.theme-light .workbench-controls input{background:#00000008;color:#18181b}\n.workbench-controls select,.workbench-controls input{flex:1;max-width:none;min-width:0}.workbench-controls .workbench-mode{flex:0 1 66px}.workbench-controls .workbench-send,.workbench-controls .workbench-stop{flex:0 0 auto}.workbench-controls [hidden]{display:none}.workbench-content select option{background:var(--bg-surface,#17181c);color:var(--text-main,#eee)}.workbench-terminal{flex:1;min-height:120px;min-width:0;overflow:hidden;padding:5px;border:1px solid #ffffff15;border-radius:10px;background:#080b0e}.workbench-terminal-header{font-size:11px;overflow-wrap:anywhere;flex-shrink:0}.workbench-terminal .xterm{height:100%}.workbench-terminal .xterm-viewport{overscroll-behavior:contain}.workbench-content{isolation:isolate}#workspaceSplit>#mainCanvas{min-width:0}body.workbench-open #agentsPanel{display:none!important}body.workbench-open #workspaceSplit>#mainCanvas{transition:none!important}\n  .workbench-browser-toolbar{display:flex;flex-direction:column;gap:8px;flex-shrink:0}.workbench-browser-toolbar .workbench-row{flex-wrap:wrap}.workbench-browser-toolbar .workbench-row>button{flex:0 0 auto}.workbench-browser-toolbar input{flex:1 1 160px!important}.workbench-browser-status{font-size:11px;color:#8e8e93;overflow-wrap:anywhere;min-height:16px}.workbench-browser-surface{flex:1;min-height:160px;background:var(--workbench-bg,#080b0e);border:1px solid #71717a33;border-radius:8px;overflow:hidden}.workbench-browser-surface iframe{width:100%;height:100%;border:0;background:#fff}.workbench-content button:where(:not(.shared-chat *)):disabled{opacity:.4;cursor:default}\n.workbench-model-menu{border:1px solid #71717a44;border-radius:14px;padding:6px;background:var(--settings-panel-bg,#14151a);color:var(--text-main,#e4e4e7);box-shadow:0 12px 40px #0005}.workbench-model-menu button{display:flex;justify-content:space-between;gap:12px;width:100%;padding:8px 10px;text-align:left;border-radius:9px;font-size:12px;overflow-wrap:anywhere}.workbench-model-menu button:hover,.workbench-model-menu button:focus-visible{background:#71717a30}.workbench-model-menu .muted{padding:10px;font-size:11px}\n/* One layout transition; the inner surface never compresses during reveal. */\n#workbenchDock{display:flex;position:relative;flex:0 0 0;width:0;min-width:0;max-width:none;min-height:0;margin-left:0;border:0;border-radius:16px;overflow:hidden;background:transparent;color:var(--text-main,#e4e4e7);font:12px var(--app-font,Inter,system-ui);opacity:0;pointer-events:none;transition:none}\n#workbenchDock.is-moving{transition:flex-basis var(--motion-panel,380ms) var(--ease-panel,ease),margin-left var(--motion-panel,380ms) var(--ease-panel,ease),opacity 180ms ease}\n#workbenchDock[hidden]{display:none}\n#workbenchDock.is-open{flex-basis:var(--dock-width,460px);margin-left:8px;opacity:1;pointer-events:auto}\n.workbench-frame{display:flex;flex-direction:column;position:relative;flex:0 0 var(--dock-width,460px);width:var(--dock-width,460px);min-width:0;min-height:0;box-sizing:border-box;overflow:hidden;border:1px solid var(--workbench-border,#71717a44);border-radius:16px;background:var(--workbench-bg,#080b0e);box-shadow:var(--workbench-shadow,none);backdrop-filter:var(--workbench-filter,none);-webkit-backdrop-filter:var(--workbench-filter,none)}\n#workbenchDock.is-moving .workbench-frame{pointer-events:none}\n@media(max-width:1000px){#workbenchDock{position:fixed;top:40px;bottom:8px;right:8px;z-index:85;flex:none;width:min(520px,calc(100vw - 16px));margin-left:0;transform:translateX(calc(100% + 16px));transition:none}#workbenchDock.is-moving{transition:transform var(--motion-panel,380ms) var(--ease-panel,ease),opacity 180ms ease}#workbenchDock.is-open{flex:none;margin-left:0;transform:translateX(0)}.workbench-frame{flex:1;width:100%}}\n@media(prefers-reduced-motion:reduce){#workbenchDock,#workbenchDock *{animation:none!important;transition:none!important}}\n#workbenchDock.is-resizing{transition:none!important;user-select:none}\n#workbenchDock.is-resizing .workbench-frame{pointer-events:none}\n";document.head.appendChild(style);
  const dock=node('aside','no-i18n');dock.id='workbenchDock';dock.hidden=true;dock.setAttribute('aria-label',I('Рабочая панель','Workspace panel'));
  const frame=node('div','workbench-frame');dock.appendChild(frame);
  const grip=node('div','workbench-grip');grip.tabIndex=0;grip.setAttribute('role','separator');grip.setAttribute('aria-orientation','vertical');grip.setAttribute('aria-label',I('Ширина рабочей панели','Workspace panel width'));frame.appendChild(grip);
  const rail=node('div','workbench-rail'),content=node('div','workbench-content');rail.setAttribute('role','tablist');rail.onkeydown=e=>{const list=[...rail.querySelectorAll('[role=tab]')],index=list.indexOf(document.activeElement);if(index>=0&&['ArrowLeft','ArrowRight','Home','End'].includes(e.key)){e.preventDefault();const next=e.key==='Home'?0:e.key==='End'?list.length-1:(index+(e.key==='ArrowRight'?1:-1)+list.length)%list.length;list[next].click();rail.querySelectorAll('[role=tab]')[next]?.focus()}};frame.append(rail,content);document.getElementById('mainCanvas').after(dock);
  const toggle=node('button','no-i18n', '▥');toggle.id='workbenchToggleBtn';toggle.type='button';toggle.title=I('Рабочая панель','Workspace panel');toggle.style.cssText='padding:3px 8px;border:1px solid #71717a44;border-radius:8px';document.getElementById('agentsToggleBtn').before(toggle);toggle.onclick=()=>setOpen(!open);
  document.getElementById('agentsToggleBtn').addEventListener('click',()=>setOpen(false,true),true);
  const home={id:'overview',kind:'overview',title:()=>I('Обзор','Overview')};tabs.push(home);active=home.id;
  let closeTimer=null;
  function syncAppearance(){const computed=getComputedStyle(document.getElementById('mainCanvas'));dock.style.setProperty('--workbench-bg',computed.background);dock.style.setProperty('--workbench-border',computed.borderColor);dock.style.setProperty('--workbench-shadow',computed.boxShadow);dock.style.setProperty('--workbench-filter',computed.backdropFilter);}
  new MutationObserver(syncAppearance).observe(document.body,{attributes:true,attributeFilter:['class']});
  let visibilityEpoch=0,motionWait=0;
  const reducedMotion=matchMedia('(prefers-reduced-motion: reduce)');
  const compactLayout=matchMedia('(max-width:1000px)');
  function finishMotion(epoch){if(epoch!==visibilityEpoch)return;motionWait++;clearTimeout(closeTimer);dock.classList.remove('is-moving');if(!open){dock.hidden=true;document.body.classList.remove('workbench-open');}else{const t=tabs.find(x=>x.id===active);if(t?.terminal)fitTerminal(t);}scheduleBrowser();}
  function settleMotion(epoch){
    clearTimeout(closeTimer);const wait=++motionWait;
    // Let CSS create/reverse its transitions, then await the current generation.
    requestAnimationFrame(()=>{if(epoch!==visibilityEpoch||wait!==motionWait)return;const animations=dock.getAnimations();if(!animations.length){finishMotion(epoch);return;}Promise.allSettled(animations.map(a=>a.finished)).then(()=>{if(wait===motionWait)finishMotion(epoch)});});
    closeTimer=setTimeout(()=>finishMotion(epoch),700);
  }
  function setOpen(value,immediate=false){
    const changed=open!==value,epoch=++visibilityEpoch;open=value;clearTimeout(closeTimer);
    if(!value)closeSecondaryModels();
    toggle.setAttribute('aria-expanded',String(value));dock.setAttribute('aria-hidden',String(!value));dock.inert=!value;
    if(value){document.body.classList.add('workbench-open');dock.hidden=false;resize(Number(state.workbenchWidth)||preferredWidth,false);state.agentsPanelOpen=false;api.applyAgentsPanelState();syncAppearance();render();}
    else if(dock.contains(document.activeElement))toggle.focus();
    if(changed&&!immediate&&!reducedMotion.matches){dock.classList.add('is-moving');void dock.offsetWidth;}
    dock.classList.toggle('is-open',value);scheduleBrowser();
    if(immediate||reducedMotion.matches){for(const animation of dock.getAnimations())animation.finish();finishMotion(epoch);}else settleMotion(epoch);
  }
  function resize(value,persist=true){const available=dock.parentElement.clientWidth*.65;const maximum=Math.max(1,Math.min(innerWidth*.65,available));width=Math.max(Math.min(280,maximum),Math.min(maximum,value));dock.style.setProperty('--dock-width',width+'px');if(persist){preferredWidth=width;state.workbenchWidth=width;}}
  grip.onpointerdown=e=>{if(e.button!==0)return;e.preventDefault();for(const animation of dock.getAnimations())animation.finish();finishMotion(visibilityEpoch);dock.classList.add('is-resizing');grip.setPointerCapture(e.pointerId);let ended=false;const move=ev=>resize(dock.getBoundingClientRect().right-ev.clientX);const end=()=>{if(ended)return;ended=true;grip.removeEventListener('pointermove',move);grip.removeEventListener('pointerup',end);grip.removeEventListener('pointercancel',end);dock.classList.remove('is-resizing');if(grip.hasPointerCapture(e.pointerId))grip.releasePointerCapture(e.pointerId);api.saveAll()};grip.addEventListener('pointermove',move);grip.addEventListener('pointerup',end);grip.addEventListener('pointercancel',end)};
  grip.onkeydown=e=>{if(['ArrowLeft','ArrowRight'].includes(e.key)){e.preventDefault();resize(width+(e.key==='ArrowLeft'?20:-20));api.saveAll()}};resize(width,false);
  window.addEventListener('resize',()=>{resize(Number(state.workbenchWidth)||preferredWidth,false);if(dock.classList.contains('is-moving'))settleMotion(visibilityEpoch)});
  reducedMotion.addEventListener('change',()=>{if(reducedMotion.matches){for(const animation of dock.getAnimations())animation.finish();finishMotion(visibilityEpoch)}});
  compactLayout.addEventListener('change',()=>{for(const animation of dock.getAnimations())animation.finish();finishMotion(visibilityEpoch)});
  function add(kind,chatId){const source=state.chats.find(c=>c.id===state.activeChatId),t={id:api.uid(),kind,chatId,draft:'',controller:null,projectId:source?.projectId||state.activeProjectId||null,workspace:root(source)};tabs.push(t);active=t.id;setOpen(true);return t}
  function closeTab(t){if(t.kind==='file'&&Object.keys(t.fileDrafts||{}).length&&!confirm(I('Закрыть файл и отбросить несохранённые изменения?','Close the file and discard unsaved changes?')))return;if(t.id==='overview'){setOpen(false);return}t.closed=true;window.DictatorSnow?.unmount(t.snowCanvas);t.recognition?.stop();window.dictatorObsidian?.dispose(t);t.browserResize?.disconnect();if(t.kind==='browser')browserCall('close',{id:t.id}).catch(()=>{});disposeTerminal(t);t.controller?.abort();tabs.splice(tabs.indexOf(t),1);if(active===t.id)active=tabs.at(-1)?.id||'overview';render()}
  function title(t){return t.kind==='chat'?(state.chats.find(c=>c.id===t.chatId)?.title||I('Второй чат','Second chat')):t.kind==='terminal'?'PowerShell':t.kind==='file'?I('Файлы','Files'):t.kind==='notes'?I('Заметки','Notes'):t.kind==='browser'?(t.browserTitle||I('Браузер','Browser')):I('Обзор','Overview')}
  function button(label,run,parent=content){const b=node('button','',label);b.type='button';b.onclick=async()=>{try{await run()}catch(error){showError(error,parent)}};parent.appendChild(b);return b}
  function showError(error,parent=content){const e=node('div','workbench-error',localError(error.message||String(error)));e.setAttribute('role','alert');parent.appendChild(e)}
  function render(){if(!open)return;for(const tab of tabs){if(tab.snowCanvas){window.DictatorSnow?.unmount(tab.snowCanvas);tab.snowCanvas=null;}tab.recognition?.stop();}closeSecondaryModels();rail.replaceChildren();for(const t of tabs){const pair=node('div','workbench-tab');const b=button(title(t),()=>{active=t.id;render()},pair);t.tabButton=b;b.setAttribute('role','tab');b.setAttribute('aria-selected',String(active===t.id));if(t.id!=='overview'){const x=button('×',()=>closeTab(t),pair);x.setAttribute('aria-label',I('Закрыть вкладку','Close tab')+': '+title(t))}rail.appendChild(pair)}button('+',()=>add('overview'),rail);button('×',()=>setOpen(false),rail).setAttribute('aria-label',I('Закрыть панель','Close panel'));if(browserHost){browserLayoutKey='hidden';browserCall('hide').catch(()=>{});}content.replaceChildren();const t=tabs.find(x=>x.id===active)||home;content.classList.remove('motion-enter');if(renderedTabId!==t.id){void content.offsetWidth;content.classList.add('motion-enter');renderedTabId=t.id;}if(t.kind==='chat')renderChat(t);else if(t.kind==='terminal')renderTerminal(t);else if(t.kind==='file')renderFile(t);else if(t.kind==='browser')renderBrowser(t);else if(t.kind==='notes')window.dictatorObsidian?.render(t,content);else renderHome(t);scheduleBrowser()}
  function renderHome(){const box=node('div','workbench-home');content.appendChild(box);for(const [kind,label]of [['notes','◈ Obsidian'],['chat',I('＋ Второй чат','＋ Second chat')],['terminal',I('⌘ Терминал PowerShell','⌘ PowerShell terminal')],['file',I('▱ Открыть файл','▱ Open a file')],['browser',I('◎ Браузер / предпросмотр','◎ Browser / preview')]])button(label,()=>add(kind),box);button(I('Рабочая папка: ','Working folder: ')+(root()||I('выбрать','choose')),async()=>{await api.pickAgentWorkspace();render()},box);if(activity.length){const pre=node('pre','',activity.join('\n'));content.appendChild(pre)}}
  let secondaryModelMenu=null,renderedTabId='';
  function closeSecondaryModels(){if(secondaryModelMenu){secondaryModelMenu.input.setAttribute('aria-expanded','false');secondaryModelMenu.menu.remove();secondaryModelMenu=null;}}
  document.addEventListener('pointerdown',e=>{if(secondaryModelMenu&&!secondaryModelMenu.menu.contains(e.target)&&!secondaryModelMenu.input.contains(e.target))closeSecondaryModels()});
  function popup(trigger,title,items,choose,searchable=false){
    if(secondaryModelMenu?.input===trigger){closeSecondaryModels();return;}
    closeSecondaryModels();const menu=node('div','dict-menu workbench-model-menu no-i18n');menu.setAttribute('role','menu');menu.setAttribute('aria-label',title);menu.appendChild(node('div','access-heading',title));trigger.setAttribute('aria-expanded','true');secondaryModelMenu={menu,input:trigger};
    const list=node('div','secondary-options');let filter=null;
    const paint=()=>{list.replaceChildren();const needle=(filter?.value||'').toLowerCase();for(const item of items.filter(x=>(x.label+' '+(x.description||'')).toLowerCase().includes(needle))){const b=button('',()=>{closeSecondaryModels();choose(item.value);(document.getElementById(trigger.id)||trigger).focus()},list);b.setAttribute('role','menuitemradio');b.dataset.choice=item.value;b.setAttribute('aria-checked',String(!!item.selected));const text=node('span','',item.label);if(item.brand){text.style.cssText='display:flex;align-items:center;gap:7px;min-width:0';DictatorBrands.lead(text,item.brand,item.model,15)}if(item.description)text.appendChild(node('small','muted',item.description));b.append(text,node('span','',item.selected?'✓':''));}if(!list.children.length)list.appendChild(node('div','muted',I('Ничего не найдено','No matches')));};
    if(trigger.dataset.chatControl==='modelPickerBtn'&&trigger.dataset.provider==='ollama')button(I('↻ Обновить','↻ Refresh'),async()=>{const key=state.keys.find(k=>k.id===trigger.dataset.keyId);await api.refreshOllamaModels(true,key);render();},menu);
    if(searchable){filter=node('input','secondary-search');filter.type='search';filter.placeholder=I('Поиск…','Search…');filter.setAttribute('aria-label',title+' · '+I('Поиск','Search'));filter.oninput=paint;menu.appendChild(filter);}menu.appendChild(list);paint();
    menu.onkeydown=e=>{if(e.key==='Escape'){e.preventDefault();e.stopPropagation();closeSecondaryModels();trigger.focus()}else if(['ArrowDown','ArrowUp','Home','End'].includes(e.key)){e.preventDefault();const buttons=[...list.querySelectorAll('button')],i=buttons.indexOf(document.activeElement);buttons[e.key==='Home'?0:e.key==='End'?buttons.length-1:e.key==='ArrowDown'?(i+1)%buttons.length:(i<=0?buttons.length:i)-1]?.focus();}};
    document.body.appendChild(menu);const r=trigger.getBoundingClientRect(),zoom=parseFloat(getComputedStyle(document.body).zoom)||1,w=Math.min(360,innerWidth-16),above=r.top-48,below=innerHeight-r.bottom-12,up=above>below;menu.style.cssText='position:fixed;z-index:110;width:'+w/zoom+'px;max-height:'+Math.min(420,Math.max(100,up?above:below))/zoom+'px;left:'+Math.max(8,Math.min(r.left,innerWidth-w-8))/zoom+'px;';menu.style.top=(up?Math.max(40,r.top-menu.getBoundingClientRect().height-6):r.bottom+6)/zoom+'px';(filter||list.querySelector('button'))?.focus();
  }
  function cloneChatPart(id,prefix){
    const copy=document.getElementById(id).cloneNode(true),map={};
    for(const element of [copy,...copy.querySelectorAll('[id]')])if(element.id){const old=element.id;map[old]=element;element.dataset.chatControl=old;element.id=prefix+'-'+old;}
    for(const element of copy.querySelectorAll('*'))for(const attribute of ['fill','stroke','filter','clip-path']){const value=element.getAttribute(attribute);if(value?.startsWith('url(#'))element.setAttribute(attribute,value.replace('url(#','url(#'+prefix+'-'));}
    return {copy,map};
  }
  function renderChat(t){
    let chat=state.chats.find(c=>c.id===t.chatId);t.keyId||=chat?.keyId||state.activeKeyId||api.chatKeys()[0]?.id||'';t.mode||='Ask';t.files||=[];
    let selected=state.keys.find(k=>k.id===t.keyId);t.model=api.resolveSelectedModel(selected,t.model||chat?.model||(selected?.id===state.activeKeyId?state.activeModel:api.pickProviderModel(selected?.provider,selected)?.model)||'');
    const pane=node('div','workbench-chat shared-chat');content.appendChild(pane);
    const background=node('canvas','secondary-snow');background.setAttribute('aria-hidden','true');pane.appendChild(background);window.DictatorSnow?.mount(background);t.snowCanvas=background;
    const select=button((chat?.title||I('Новый чат','New chat'))+' ▾',()=>popup(select,I('Чат правой панели','Right panel chat'),[{value:'',label:I('Новый чат','New chat'),selected:!t.chatId},...state.chats.filter(c=>!c.archived).map(c=>({value:c.id,label:c.title||I('Без названия','Untitled'),selected:c.id===t.chatId}))],value=>{t.chatId=value||null;const c=state.chats.find(c=>c.id===value);t.keyId=c?.keyId||state.activeKeyId;t.model=c?.model||'';render()},true),pane);select.className='workbench-chat-picker';select.setAttribute('aria-label',I('Чат правой панели','Right panel chat'));select.setAttribute('aria-haspopup','menu');
    const hero=cloneChatPart('emptyHero',t.id).copy;hero.classList.remove('hidden');pane.appendChild(hero);t.heroNode=hero;
    const messages=node('div','workbench-messages no-i18n');pane.appendChild(messages);t.messagesNode=messages;
    const {copy:stack,map:q}=cloneChatPart('composerStack',t.id);stack.classList.add('secondary-composer-stack');pane.appendChild(stack);
    for(const id of ['keyMenu','modelMenu','effortMenu','attachMenu','voiceDock','slashMenu'])q[id]?.remove();
    const input=q.promptInput,keys=q.keyPickerBtn,models=q.modelPickerBtn,mode=q.toggleModeBtn,send=q.sendBtn,stop=q.stopBtn;
    input.setAttribute('aria-label',I('Сообщение во втором чате…','Message in second chat…'));input.value=t.draft||'';input.rows=1;input.oninput=()=>{t.draft=input.value;input.style.height='auto';input.style.height=Math.min(160,input.scrollHeight)+'px'};
    q.keyPickerLabel.textContent=selected?.label||selected?.provider||I('Выбрать','Choose');q.modelPickerLabel.textContent=t.model||'—';
    DictatorBrands.lead(keys,selected?.provider,'',14);DictatorBrands.lead(q.modelSparkIcon,selected?.provider,t.model,15);
    keys.setAttribute('aria-label',I('Провайдер второго чата','Second chat provider'));keys.setAttribute('aria-haspopup','menu');models.setAttribute('aria-label',I('Модель второго чата','Second chat model'));models.setAttribute('aria-haspopup','menu');
    keys.onclick=()=>popup(keys,I('Провайдер','Provider'),api.chatKeys().map(k=>({value:k.id,label:k.label||k.provider,brand:k.provider,selected:k.id===t.keyId})),value=>{(t.modelsByKey||={})[t.keyId]=t.model;t.keyId=value;const k=state.keys.find(k=>k.id===value);t.model=api.resolveSelectedModel(k,t.modelsByKey[value]||api.pickProviderModel(k?.provider,k)?.model||'');if(chat){chat.keyId=value;chat.model=t.model;}api.saveAll();render();if(k?.provider==='ollama')api.refreshOllamaModels(false,k,true)},true);
    models.dataset.provider=selected?.provider||'';models.dataset.keyId=selected?.id||'';
    models.onclick=()=>{
      const choices=api.modelChoices(selected).map(model=>({value:model.model,label:model.label||model.model,brand:selected?.provider,model:model.model,selected:model.model===t.model}));
      const scan={value:'__dictator_search_local__',label:I('Поиск по всем портам localhost','Search all localhost ports')};
      if(selected?.provider==='ollama')choices.unshift(scan);
      popup(models,I('Модели · ','Models · ')+(selected?.label||selected?.provider||''),choices,value=>{
        if(selected?.provider==='ollama'&&value===scan.value){api.refreshOllamaModels(true,selected,false,true);return;}
        t.model=value;if(chat)chat.model=value;api.saveAll();render();
      },true);
    };
    const modeNames={Ask:I('Чат','Ask'),Agent:I('Агент','Agent'),Plan:I('План','Plan')};q.modeLabel.textContent=modeNames[t.mode];mode.classList.remove('hidden');mode.setAttribute('aria-label',I('Режим второго чата','Second chat mode'));mode.setAttribute('aria-haspopup','menu');mode.onclick=()=>popup(mode,I('Режим','Mode'),[['Agent','◈',I('Работа над задачей с инструментами','Work on tasks with tools')],['Plan','☷',I('Анализ и пошаговый план','Analysis and step-by-step plan')],['Ask','◎',I('Вопросы и ответы в чате','Questions and answers')]].map(([value,icon,description])=>({value,label:icon+' '+modeNames[value],description,selected:t.mode===value})),value=>{t.mode=value;q.modeLabel.textContent=modeNames[value]});
    const access=q.computerAccessBtn;access.textContent=((chat?.accessPolicy||t.accessPolicy||accessFor(chat))==='full'?'⚠ ':'◈ ')+accessNames()[chat?.accessPolicy||t.accessPolicy||accessFor(chat)];access.dataset.access=chat?.accessPolicy||t.accessPolicy||accessFor(chat);access.setAttribute('aria-label',I('Доступ второго чата','Second chat access'));access.onclick=()=>popup(access,I('Доступ к компьютеру','Computer access'),[...Object.entries(accessNames()).map(([value,label])=>({value,label,selected:(chat?.accessPolicy||t.accessPolicy||state.agentAccess||'ask')===value})),{value:'folder',label:I('▱ Выбрать рабочую папку','▱ Choose working folder')},{value:'default',label:I('Профиль пользователя · без выбранной папки','User profile · no selected folder')}],async value=>{if(value==='folder'){const before=state.agentWorkspace;const picked=await api.pickAgentWorkspace();if(picked){t.workspace=state.agentWorkspace;if(chat){chat.workspace=t.workspace;chat.useDefaultDirectory=false;}}state.agentWorkspace=before;}else if(value==='default'){t.workspace='';if(chat){chat.workspace='';chat.useDefaultDirectory=true;}}else{t.accessPolicy=value;if(chat)chat.accessPolicy=value;}api.saveAll();render()});
    const effortLabel=value=>I(({none:'Без рассуждений',minimal:'Минимальный',low:'Низкий',medium:'Средний',high:'Высокий',xhigh:'Очень высокий',max:'Максимальный',default:'По умолчанию'})[value]||api.EFFORT_LABELS[value]||value,api.EFFORT_LABELS[value]||value);
    const options=api.modelEffortOptions(selected?.provider,t.model);q.effortWrap.classList.toggle('hidden',!options.length);const effort=api.selectedModelEffort(selected?.provider,t.model,options);q.effortToggleBtn.textContent=(effortLabel(effort)||'Medium')+' ▾';q.effortToggleBtn.onclick=()=>popup(q.effortToggleBtn,I('Глубина рассуждения','Reasoning effort'),options.map(value=>({value,label:effortLabel(value),selected:value===effort})),value=>{state.modelEfforts[api.effortStateKey(selected.provider,t.model)]=value;api.saveAll();api.updateEffortUI();render()});
    t.statusNode=q.statusLabel;q.promptTokenPreview.textContent='';q.regenBtn.classList.add('hidden');
    for(const id of ['snowCapSvg','frostOverlaySvg']){q[id].dataset.seasonal='';q[id].toggleAttribute('hidden',!state.showSnow);q[id].style.display='';}
    const chips=q.attachChipWrap;function paintFiles(){chips.replaceChildren();chips.classList.toggle('hidden',!t.files.length);for(const file of t.files){const b=button(file.name+' ×',()=>{t.files=t.files.filter(f=>f!==file);paintFiles()},chips);b.setAttribute('aria-label',I('Убрать файл ','Remove file ')+file.name);}}
    q.attachBtn.onclick=()=>q.fileAttachInput.click();q.fileAttachInput.onchange=async()=>{try{for(const file of q.fileAttachInput.files){if(file.size>5*1024*1024)throw Error(I('Файл слишком большой (максимум 5 МБ)','File exceeds 5 MB'));t.files.push({name:file.name,content:/\.zip$/i.test(file.name)?await api.extractZipToText(file):(await file.text()).slice(0,60000)});}paintFiles()}catch(e){api.showToast(e.message)}q.fileAttachInput.value='';};paintFiles();
    q.micBtn.onclick=()=>{const Speech=window.SpeechRecognition||window.webkitSpeechRecognition;if(!Speech){api.showToast(I('Голосовой ввод недоступен в этом браузере','Voice input is unavailable in this browser'));return;}if(t.recognition){t.recognition.stop();return;}const recognition=new Speech();t.recognition=recognition;recognition.lang=state.lang==='ru'?'ru-RU':'en-US';recognition.onresult=e=>{input.value+=(input.value?' ':'')+e.results[0][0].transcript;input.dispatchEvent(new Event('input'))};recognition.onend=()=>{t.recognition=null;q.micBtn.classList.remove('is-recording')};recognition.onerror=e=>api.showToast(I('Голосовой ввод: ','Voice input: ')+e.error);q.micBtn.classList.add('is-recording');recognition.start();};
    const quick=q.emptyQuickActions;t.quickNode=quick;quick.querySelectorAll('button').forEach((b,index)=>{b.onclick=()=>{if(index===1){api.openKeysHub();return;}input.value=I(index===0?'Создай современное веб-приложение: ':'Разбери и улучши этот код: ',index===0?'Build a modern web app: ':'Review and improve this code: ');input.dispatchEvent(new Event('input'));input.focus();};});
    const shortCommands=[['/plan ',I('Пошаговый план','Step-by-step plan')],['/code ',I('Рабочий код','Working code')],['/fix ',I('Найти и исправить баг','Find and fix a bug')],['/keys',I('Открыть ключи API','Open API keys')]];
    input.addEventListener('input',()=>{const slash=/^\/[a-z]*$/i.test(input.value);if(!slash){if(secondaryModelMenu?.input===input)closeSecondaryModels();return;}if(secondaryModelMenu?.input===input)closeSecondaryModels();popup(input,I('Команды','Actions'),shortCommands.filter(([cmd])=>cmd.startsWith(input.value)).map(([value,description])=>({value,label:value,description})),value=>{if(value==='/keys'){input.value=t.draft='';api.openKeysHub();return;}if(value==='/plan '){t.mode='Plan';q.modeLabel.textContent=modeNames.Plan;}input.value=t.draft=value;input.focus();});input.focus();});
    t.queueNode = q.chatQueueView;
    t.queueNode.replaceChildren();
    send.classList.add('workbench-send');
    stop.classList.add('workbench-stop');
    t.sendButton = send;
    t.stopButton = stop;
    send.onclick = () => {
      const text = input.value.trim();
      if (!text && !t.files.length) return;
      selected = state.keys.find(k => k.id === t.keyId);
      if (!selected || (!t.model && selected.provider!=='ollama')) { api.showToast(I('Выберите провайдера и модель', 'Choose a provider and model')); return; }
      if (!chat) {
        chat = {id:api.uid(),title:text.slice(0,40)||t.files[0]?.name,messages:[],createdAt:Date.now(),keyId:selected.id,model:t.model,projectId:t.projectId,workspace:t.workspace||'',accessPolicy:t.accessPolicy};
        state.chats.push(chat);
        t.chatId = chat.id;
        select.textContent = chat.title + ' ▾';
        refreshTitles();
      }
      const job = {
        id: api.uid(), chatId: chat.id, lane: t, text, files: t.files.slice(),
        keyId: selected.id, model: api.resolveSelectedModel(selected,t.model), mode: t.mode,
        run: (queued, controller) => runSecondaryMessage(t, queued, controller)
      };
      t.draft = '';
      t.files = [];
      input.value = '';
      input.style.height = 'auto';
      paintFiles();
      paintChat(t);
      return api.enqueueChatMessage(job);
    };
    stop.onclick = () => api.stopChat(t.chatId);
    input.onkeydown = e => {
      if (e.key === 'ArrowDown' && secondaryModelMenu?.input === input) {
        e.preventDefault();
        secondaryModelMenu.menu.querySelector('button')?.focus();
        return;
      }
      if (e.key === 'Enter' && !e.shiftKey && !e.isComposing && (!state.sendOnCtrlEnter || e.ctrlKey || e.metaKey)) {
        e.preventDefault();
        send.click();
      }
    };
    paintChat(t);
  }

  async function runSecondaryMessage(t, job, controller) {
    const chat = state.chats.find(item => item.id === job.chatId);
    const key = state.keys.find(item => item.id === job.keyId);
    if (!chat) return;
    if (!key) throw Error(I('Провайдер сообщения в очереди удалён', 'The queued message provider was removed'));
    let model=job.model;
    const { mode } = job;
    const signal = controller.signal;
    const fullText = job.text + job.files.map(file =>
      '\n\n<attached_file name=' + JSON.stringify(file.name) + '>\n' + file.content + '\n</attached_file>').join('');
    t.busy = true;
    t.busyChatId = chat.id;
    t.controller = controller;
    chat.keyId = key.id;
    chat.model = model;
    chat.messages.push({role:'user',content:fullText,displayContent:job.text||I('Прикреплённые файлы','Attached files')});
    const imageStartedAt=Date.now();
    const placeholder = {role:'assistant',content:'',imagePending:api.expectsImage(job.text),model:model+' ('+(key.label||key.provider)+')'};
    const local = api.isLocalAgentProvider(key.provider);
    if (local || mode !== 'Ask' || placeholder.imagePending) chat.messages.push(placeholder);
    const update = () => {
      paintChat(t);
      if (state.activeChatId === chat.id) api.renderMessages();
    };
    update();
    api.saveAll();
    try {
      signal.throwIfAborted();
      if (key.provider==='ollama' && !model) {
        model=await api.prepareOllamaModel(key,signal);
        chat.model=model;
        placeholder.model=model+' ('+(key.label||key.provider)+')';
        if (t.chatId===chat.id && t.keyId===key.id && !t.model) {
          t.model=model;
          if (open && active===t.id) render();
        }
      }
      if (mode !== 'Ask') await ensureWorkspace(chat);
      let response;
      if (local) {
        const status = await api.ensureLocalBridge(key.provider);
        if (!status?.running) throw Error(I('Агент не запущен','Agent is offline'));
        response = await api.callLocalAgent(key.provider,key,model,chat,signal,partial => {
          placeholder.content = partial.content;
          placeholder.actions = partial.actions;
          update();
        },{mode});
      } else if (mode !== 'Ask' && key.subscription) {
        response = await runAgent(key,model,chat,signal,placeholder,mode,update);
      } else if (mode !== 'Ask') {
        response = await api.runToolAgent(key,model,chat,signal,placeholder,{mode,secondary:true,onUpdate:update});
      } else {
        response = await api.callLLM(key,model,chat.messages,signal,{chat,mode});
      }
      signal.throwIfAborted();
      placeholder.content = response.text;
      placeholder.usage = response.usage;
      placeholder.images=response.images||[];
      delete placeholder.imagePending;
      if (local || mode !== 'Ask') placeholder.imageTurn={startedAt:imageStartedAt,finishedAt:Date.now()};
      if (response.actions) placeholder.actions = response.actions;
      if (response.reasoningSummary) placeholder.reasoningSummary = response.reasoningSummary;
      if (!chat.messages.includes(placeholder)) chat.messages.push(placeholder);
    } catch (error) {
      placeholder.transportError = true;
      const aborted = signal.aborted || error.name==='AbortError';
      const limit = aborted ? null : api.createRateLimitNotice(error);
      if (limit) api.messageWithRateLimit(placeholder,limit);
      else {
        const notice = aborted ? I('Остановлено','Stopped') : error.message;
        placeholder.content = [placeholder.content,notice].filter(Boolean).join('\n\n');
      }
      if (!chat.messages.includes(placeholder)) chat.messages.push(placeholder);
    } finally {
      t.busy = false;
      t.busyChatId = null;
      t.controller = null;
      update();
      api.saveAll();
      api.renderChatList();
    }
  }

  function refreshChatSend() {
    for (const t of tabs) {
      if (!t.sendButton?.isConnected) continue;
      const busy = api.requestBusy(t.chatId);
      const waiting = busy || t.busy || !t.queueNode?.hidden;
      const label = waiting ? I('В очередь', 'Queue message') : I('Отправить', 'Send');
      t.sendButton.setAttribute('aria-label', label);
      t.sendButton.title = label;
      t.stopButton.hidden = !busy;
      t.stopButton.classList.toggle('hidden', !busy);
      const status = t.statusNode;
      if (status) status.textContent = busy ? I('• Работаю','• Working') : I('• Готово','• Ready');
    }
  }

  function paintChat(t) {
    if (!t.messagesNode?.isConnected) return;
    const chat = state.chats.find(c => c.id === t.chatId);
    const empty = !chat?.messages.length;
    t.heroNode?.classList.toggle('hidden',!empty);
    t.quickNode?.classList.toggle('hidden',!empty||!state.showTips);
    t.messagesNode.classList.toggle('hidden',empty);
    api.renderChatQueue(t.queueNode,t.chatId);
    api.renderChatMessages(t.messagesNode,chat||{messages:[]},api.requestBusy(t.chatId));
    refreshChatSend();
  }

  const externalTerminals=new Set();

  function disposeTerminal(t) {
    t.closed=true;
    t.terminalResize?.disconnect();
    clearTimeout(t.fitTimer);
    clearTimeout(t.timer);
    t.terminal?.dispose();
    if(t.runtimeId) request('stop',{id:t.runtimeId}).catch(()=>{});
    externalTerminals.delete(t);
  }

  function terminalInput(t,text,binary=false) {
    if(t.closed || t.ended)return;
    if(!t.runtimeId){(t.earlyInput||=[]).push({text,binary});return;}
    const input=binary?Uint8Array.from(text,char=>char.charCodeAt(0)):new TextEncoder().encode(text);
    for(let offset=0;offset<input.length;offset+=8192){
      const bytesBase64=btoa(String.fromCharCode(...input.subarray(offset,offset+8192)));
      t.inputChain=(t.inputChain||Promise.resolve()).then(()=>{
        if(!t.closed && !t.ended)return request('write',{id:t.runtimeId,raw:true,bytesBase64});
      }).catch(error=>{if(!t.closed)api.showToast(error.message)});
    }
  }

  function fitTerminal(t) {
    if(!t.terminalHost?.isConnected || !t.terminalHost.clientWidth || !t.terminalHost.clientHeight)return;
    try {
      t.fit.fit();
      const key=t.terminal.cols+'x'+t.terminal.rows;
      if(t.runtimeId && !t.ended && t.lastSize!==key){
        t.lastSize=key;
        request('resize',{id:t.runtimeId,cols:t.terminal.cols,rows:t.terminal.rows}).catch(()=>{});
      }
    } catch {}
  }

  async function renderTerminal(t,container=content) {
    if(!window.Terminal || !window.FitAddon){
      showError(new Error(I('Модуль терминала недоступен.','The terminal module is unavailable.')),container);
      return;
    }
    const header=node('div','workbench-terminal-header no-i18n',t.workspace||I('Профиль пользователя','User profile'));
    container.appendChild(header);
    if(!t.terminal){
      t.terminalHost=node('div','workbench-terminal no-i18n');
      t.terminalHost.setAttribute('aria-label',I('Интерактивный PowerShell','Interactive PowerShell'));
      t.terminalHost.onkeydown=e=>{if(!(e.ctrlKey&&e.altKey))e.stopPropagation()};
      t.terminal=new window.Terminal({cursorBlink:true,convertEol:false,scrollback:10000,fontSize:13,
        fontFamily:'Consolas, monospace',theme:{background:'#080b0e',foreground:'#e4e4e7'},allowTransparency:true});
      t.fit=new window.FitAddon.FitAddon();
      t.terminal.loadAddon(t.fit);
      container.appendChild(t.terminalHost);
      t.terminal.open(t.terminalHost);
      t.terminal.onData(data=>terminalInput(t,data));
      t.terminal.onBinary(data=>terminalInput(t,data,true));
      t.terminalResize=new ResizeObserver(()=>{clearTimeout(t.fitTimer);t.fitTimer=setTimeout(()=>fitTerminal(t),60)});
      t.terminalResize.observe(t.terminalHost);
    }else container.appendChild(t.terminalHost);
    const actions=node('div','workbench-row');
    container.appendChild(actions);
    button(I('Прервать · Ctrl+C','Interrupt · Ctrl+C'),()=>terminalInput(t,'\x03'),actions);
    button(I('Завершить сессию','End session'),()=>t.runtimeId&&request('stop',{id:t.runtimeId}),actions);
    button(I('Новый терминал','New terminal'),()=>{
      if(t.restart) return t.restart();
      add('terminal');
    },actions);
    fitTerminal(t);
    if(t.runtimeId||t.starting){t.terminal.focus();return;}
    t.starting=true;
    try{
      const result=await request('start',{kind:'terminal',root:t.workspace||'',cols:t.terminal.cols,rows:t.terminal.rows});
      if(t.closed){await request('stop',{id:result.id});return;}
      t.runtimeId=result.id;
      for(const value of t.earlyInput||[])terminalInput(t,value.text,value.binary);
      t.earlyInput=[];t.offset=0;t.lastSize='';
      fitTerminal(t);
      pollTerminal(t);
      if(t.terminalHost.isConnected)t.terminal.focus();
    }catch(error){if(!t.closed)t.terminal.writeln('\r\n'+localError(error.message));}
    finally{t.starting=false;}
  }

  async function pollTerminal(t){
    if(t.closed)return;
    try{
      const result=await request('poll?id='+encodeURIComponent(t.runtimeId)+'&offset='+Number(t.offset||0));
      if(t.closed)return;
      t.runtimeReady=result.status==='running';
      if(result.reset && t.offset)t.terminal.reset();
      if(result.dataBase64)t.terminal.write(Uint8Array.from(atob(result.dataBase64),char=>char.charCodeAt(0)));
      t.offset=result.offset??t.offset;
      if(!['completed','stopped','error'].includes(result.status) || result.finished===false){
        t.timer=setTimeout(()=>pollTerminal(t),t.terminalHost.isConnected&&t.terminalHost.clientHeight?65:500);
        return;
      }
      t.ended=true;
      t.terminal.writeln('\r\n'+(result.error?localError(result.error):I('Сессия завершена','Session ended')));
    }catch(error){
      if(!t.closed){t.ended=true;t.terminal.writeln('\r\n'+localError(error.message));}
    }
  }

  function mountTerminal(container,workspace=''){
    let session;
    function start(){
      if(session)disposeTerminal(session);
      session={workspace,restart:start};
      externalTerminals.add(session);
      container.replaceChildren();
      return renderTerminal(session,container);
    }
    void start();
    return ()=>disposeTerminal(session);
  }

  async function renderFile(t){t.workspace||=root();const view=node('div','workbench-file-view');content.appendChild(view);const owner=view;const attach=()=>owner.isConnected&&active===t.id;button(I('Выбрать рабочую папку','Choose working folder'),async()=>{if(Object.keys(t.fileDrafts||{}).length&&!confirm(I('Сменить папку и отбросить несохранённые изменения?','Change folder and discard unsaved changes?')))return;await api.pickAgentWorkspace();if(root()===t.workspace)return;t.workspace=root();t.fileDrafts={};t.path='.';render()},view);const path=node('input','no-i18n');path.value=t.path||'.';path.setAttribute('aria-label',I('Путь внутри рабочей папки','Path inside working folder'));view.appendChild(path);button(I('Открыть','Open'),()=>{t.path=path.value;render()},view);try{const result=await tool('list_dir',{path:t.path||'.'},t.workspace);if(!attach())return;for(const entry of result.entries||[]){button((entry.directory?'▱ ':'')+entry.name,()=>{t.path=(t.path&&t.path!=='.'?t.path+'/':'')+entry.name;render()},view);}if(t.path&&t.path!=='.')button('..',()=>{t.path=t.path.split(/[\\/]/).slice(0,-1).join('/')||'.';render()});}catch(error){try{const filePath=t.path;const result=await tool('read_file',{path:filePath,raw:true},t.workspace);if(!attach()||t.path!==filePath)return;const editor=node('textarea','workbench-output no-i18n');t.fileDrafts||={};editor.value=t.fileDrafts[filePath]??result.content??'';editor.oninput=()=>t.fileDrafts[filePath]=editor.value;editor.setAttribute('aria-label',I('Содержимое файла','File contents'));view.appendChild(editor);button(I('Сохранить файл','Save file'),async()=>{const drafts=t.fileDrafts;await tool('write_file',{path:filePath,content:editor.value},t.workspace);delete drafts[filePath];api.showToast(I('Файл сохранён','File saved'))})}catch(error){if(attach())showError(error,view)}}}
  const browserHost=window.dictatorBrowserNative;let browserLayoutKey='',browserFrame=0;
  function browserCall(action,args={}){return browserHost?browserHost.call(action,args):Promise.reject(Error(I('Встроенный браузер доступен в десктоп-приложении','The embedded browser is available in the desktop app')))}
  function scheduleBrowser(){if(browserFrame)return;browserFrame=requestAnimationFrame(()=>{browserFrame=0;syncBrowserSurface()})}
  let ultraBrowser=null;
  function mountBrowser(pane){
    if(pane?.ownerDocument!==document.getElementById('ultraFrame')?.contentDocument)throw Error('Invalid browser pane');
    ultraBrowser?.dispose();
    const t={id:api.uid(),kind:'browser',pane},doc=pane.ownerDocument,drawer=doc.getElementById('drawerWorkspacePane');
    ultraBrowser=t;
    const mutations=new MutationObserver(scheduleBrowser);
    for(const element of [drawer,doc.body,doc.getElementById('wsToolPane'),doc.getElementById('wsToolBody')])if(element)mutations.observe(element,{attributes:true,attributeFilter:['class'],childList:true});
    const events=['scroll','transitionend','transitionstart','animationend','toggle','close','click'];
    for(const event of events)doc.addEventListener(event,scheduleBrowser,true);
    const refresh=()=>{pane.replaceChildren();renderBrowser(t,pane)};
    doc.defaultView.addEventListener('ultra-language',refresh);
    t.dispose=()=>{
      if(t.closed)return;
      doc.defaultView?.removeEventListener('pagehide',t.dispose);t.closed=true;mutations.disconnect();t.browserResize?.disconnect();
      doc.defaultView?.removeEventListener('ultra-language',refresh);
      for(const event of events)doc.removeEventListener(event,scheduleBrowser,true);
      if(ultraBrowser===t)ultraBrowser=null;
      if(t.browserReady)browserCall('close',{id:t.id}).catch(()=>{});
      scheduleBrowser();
    };
    doc.defaultView.addEventListener('pagehide',t.dispose,{once:true});
    refresh();
    return t.dispose;
  }
  function syncBrowserSurface(){
    if(!browserHost)return;
    const ultra=document.body.classList.contains('ultra-active');
    const t=ultra?ultraBrowser:tabs.find(t=>t.id===active&&t.kind==='browser');
    const doc=t?.pane?.ownerDocument||document,drawer=ultra?doc.getElementById('drawerWorkspacePane'):dock;
    const showing=ultra?drawer?.classList.contains('is-open'):open;
    const moving=showing&&[drawer,ultra?document.getElementById('ultraShell'):content].some(el=>el?.getAnimations().some(a=>a.playState==='running'&&a.effect?.getTiming().iterations!==Infinity));
    const surface=t?.browserSurface;
    const visible=!!(showing&&t?.browserReady&&surface?.isConnected&&!document.body.matches('.modal-locked,.prism-active')&&!document.querySelector('.modal-shell.is-visible,dialog[open]')&&!doc.querySelector('dialog[open]')&&!moving&&!document.hidden);
    if(moving)scheduleBrowser();
    const hide=()=>{if(browserLayoutKey!=='hidden'){browserLayoutKey='hidden';browserCall('hide').catch(()=>{})}};
    if(!visible)return hide();
    const r=surface.getBoundingClientRect(),scale=window.devicePixelRatio||1;
    const frame=ultra?document.getElementById('ultraFrame'):null,offset=frame?.getBoundingClientRect();
    const clip=(ultra?doc.getElementById('wsToolPane'):content).getBoundingClientRect();
    const x=Math.max(r.left+1,clip.left,0),y=Math.max(r.top+1,clip.top,0),right=Math.min(r.right-1,clip.right,doc.documentElement.clientWidth),bottom=Math.min(r.bottom-1,clip.bottom,doc.documentElement.clientHeight);
    const dx=offset?.left||0,dy=offset?.top||0;
    if(right<=x||bottom<=y)return hide();
    for(const [a,b] of [[x+2,y+2],[right-2,y+2],[(x+right)/2,(y+bottom)/2],[x+2,bottom-2],[right-2,bottom-2]]){
      if(doc.elementFromPoint(a,b)!==surface||(frame&&document.elementFromPoint(a+dx,b+dy)!==frame))return hide();
    }
    const bounds={x:Math.round((x+dx)*scale),y:Math.round((y+dy)*scale),width:Math.round((right-x)*scale),height:Math.round((bottom-y)*scale)};
    const key=t.id+JSON.stringify(bounds);if(key===browserLayoutKey)return;browserLayoutKey=key;
    browserCall('layout',{id:t.id,visible:true,bounds}).catch(error=>{browserLayoutKey='';if(!t.closed)browserStatus(t,error.message)});
  }
  function browserStatus(t,error){if(!t.browserStatus?.isConnected)return;t.browserStatus.textContent=error||(t.browserState?.loading?I('Загрузка…','Loading…'):t.browserState?.error?I('Не удалось открыть страницу. Проверьте адрес и соединение.','Could not open the page. Check its address and connection.'):t.url?I('Готово','Ready'):I('Введите адрес сайта и нажмите Enter','Enter a website address and press Enter'));t.browserStatus.classList.toggle('workbench-error',!!error||!!t.browserState?.error);}
  browserHost?.subscribe(data=>{const t=ultraBrowser?.id===data.id?ultraBrowser:tabs.find(t=>t.id===data.id&&t.kind==='browser');if(!t||t.closed)return;t.browserState=data;if(data.url&&data.url!=='about:blank'){t.url=data.url;if(!t.addressDirty){t.urlDraft=data.url;if(t.browserAddress)t.browserAddress.value=data.url;}}t.browserTitle=data.title;if(t.tabButton?.isConnected)t.tabButton.textContent=title(t);if(t.browserBack)t.browserBack.disabled=!data.canGoBack;if(t.browserForward)t.browserForward.disabled=!data.canGoForward;if(t.browserReload)t.browserReload.textContent=data.loading?'×':'↻';browserStatus(t);});
  new ResizeObserver(scheduleBrowser).observe(dock);new MutationObserver(scheduleBrowser).observe(document.body,{attributes:true,attributeFilter:['class']});
  for(const event of ['visibilitychange','toggle','close','click','animationend','transitionend'])document.addEventListener(event,scheduleBrowser,true);window.addEventListener('resize',scheduleBrowser);document.addEventListener('scroll',scheduleBrowser,true);
  function browserUrl(value){let text=String(value||'').trim();if(!text)throw Error(I('Введите адрес сайта','Enter a website address'));if(!/^[a-z][a-z\d+.-]*:\/\//i.test(text)&&!/^\w+:/i.test(text.replace(/:\d+/g,'')))text=(/^(localhost|127\.0\.0\.1|\[::1\])(?=[:/]|$)/i.test(text)?'http://':'https://')+text;let url;try{url=new URL(text)}catch{throw Error(I('Некорректный адрес сайта','Invalid website address'))}if(!url.hostname||/\s|%20/i.test(url.hostname)||!['http:','https:'].includes(url.protocol)||url.username||url.password||url.origin===location.origin)throw Error(I('Укажите HTTP/HTTPS-адрес сайта вне Dictator','Use an HTTP/HTTPS website address outside Dictator'));return url.href;}
  function renderBrowser(t,contentOverride){
    const target=contentOverride||content;
    const toolbar=node('div','workbench-browser-toolbar no-i18n'),navigation=node('div','workbench-row'),address=node('input','no-i18n');toolbar.appendChild(navigation);target.appendChild(toolbar);
    
    const move=async(action)=>{
      try{
        if(browserHost)return await browserCall(action,{id:t.id});
        if(!t.previewFrame)return;
        const index=t.previewIndex+(action==='back'?-1:action==='forward'?1:0);
        if(t.previewHistory[index])preview(t.previewHistory[index],index);
      }catch(error){browserStatus(t,error.message)}
    };
    const back=button('←',()=>move('back'),navigation),forward=button('→',()=>move('forward'),navigation),reload=button(t.browserState?.loading?'×':'↻',()=>move(t.browserState?.loading?'stop':'reload'),navigation);
    for(const [b,ru,en]of [[back,'Назад','Back'],[forward,'Вперёд','Forward'],[reload,'Обновить / остановить','Reload / stop']])b.setAttribute('aria-label',I(ru,en));
    t.browserBack=back;t.browserForward=forward;t.browserReload=reload;back.disabled=!t.browserState?.canGoBack;forward.disabled=!t.browserState?.canGoForward;reload.disabled=!t.url;
    address.value=t.urlDraft||t.url||'';address.placeholder='https://example.com · localhost:3000';address.setAttribute('aria-label',I('Адрес сайта','Website address'));address.oninput=()=>{t.urlDraft=address.value;t.addressDirty=true;};t.browserAddress=address;navigation.appendChild(address);
    const status=node('div','workbench-browser-status no-i18n');status.setAttribute('role','status');t.browserStatus=status;toolbar.appendChild(status);
    const surface=node('div','workbench-browser-surface no-i18n');surface.setAttribute('aria-label',I('Область браузера','Browser page'));t.browserSurface=surface;target.appendChild(surface);
    const preview=(url,index)=>{
      if(index===undefined){t.previewHistory=(t.previewHistory||[]).slice(0,(t.previewIndex??-1)+1);t.previewHistory.push(url);if(t.previewHistory.length>100)t.previewHistory.shift();index=t.previewHistory.length-1}
      t.previewIndex=index;t.browserState={canGoBack:index>0,canGoForward:index<t.previewHistory.length-1};
      back.disabled=!t.browserState.canGoBack;forward.disabled=!t.browserState.canGoForward;
      address.value=t.url=t.urlDraft=url;t.addressDirty=false;t.previewFrame.src=url;
    };
    const navigate=async()=>{try{const value=browserUrl(address.value);t.url=t.urlDraft=value;t.addressDirty=false;t.browserNavigated=true;address.value=value;reload.disabled=false;
      if(browserHost){await ensureBrowser();if(!t.closed)await browserCall('navigate',{id:t.id,url:value});}else{if(!t.previewFrame){t.previewFrame=node('iframe');t.previewFrame.title=I('Предпросмотр сайта','Website preview');t.previewFrame.setAttribute('sandbox','allow-scripts allow-forms');surface.appendChild(t.previewFrame)}preview(value);status.textContent=I('Предпросмотр: для сайтов с запретом встраивания используйте десктоп-браузер или внешнее окно.','Preview: sites that block embedding need the desktop browser or an external window.');}}catch(error){browserStatus(t,error.message)}};
    button(I('Перейти','Go'),navigate,navigation);button(I('Открыть во внешнем браузере','Open in external browser'),()=>{try{const value=browserUrl(address.value);window.open(value,'_blank','noopener')}catch(e){browserStatus(t,e.message)}},toolbar);
    address.onkeydown=e=>{if(e.key==='Enter'){e.preventDefault();navigate()}else if(e.key==='Escape'){e.preventDefault();e.stopPropagation();address.value=t.urlDraft=t.url||'';t.addressDirty=false;browserStatus(t);}};
    const ensureBrowser=()=>{if(t.browserReady)return Promise.resolve();if(t.browserStarting)return t.browserStarting;t.browserStarting=browserCall('create',{id:t.id}).then(async()=>{if(t.closed){await browserCall('close',{id:t.id});return;}t.browserReady=true;browserLayoutKey='';scheduleBrowser();}).finally(()=>t.browserStarting=null);return t.browserStarting;};
    t.browserResize?.disconnect();t.browserResize=new ResizeObserver(scheduleBrowser);t.browserResize.observe(surface);browserStatus(t);
    if(browserHost)ensureBrowser().then(()=>{if(t.url&&!t.browserNavigated){t.browserNavigated=true;return browserCall('navigate',{id:t.id,url:t.url})}}).catch(error=>browserStatus(t,error.message));
    else if(t.previewFrame)surface.appendChild(t.previewFrame);scheduleBrowser();
  }

  const activity=[];function log(text){activity.push(text);if(activity.length>100)activity.shift();if(open&&tabs.find(t=>t.id===active)?.kind==='overview'){const pre=content.querySelector('pre');if(pre)pre.textContent=activity.join('\n');else content.appendChild(node('pre','',activity.join('\n')))}}
  let permissionQueue=Promise.resolve();
  function permission(toolName,input,signal){const pending=permissionQueue.then(()=>showPermission(toolName,input,signal));permissionQueue=pending.catch(()=>false);return pending;}
  async function showPermission(toolName,input,signal){if(signal?.aborted)return false;return new Promise(resolve=>{
    const shell=node('div','modal-shell fixed inset-0 hidden items-center justify-center bg-black/75 p-4 no-i18n'),card=node('div','dict-dialog permission-card');shell.appendChild(card);
    const command=input.command||input.cmd;const file=input.file_path||input.path;const isCommand=!!command||/command|bash|powershell/i.test(toolName);
    card.append(node('h2','',isCommand?I('Разрешить выполнение команды?','Allow this command?'):I('Разрешить действие агента?','Allow this agent action?')),node('p','',isCommand?I('Агент запрашивает выполнение команды на этом компьютере.','The agent requests a command on this computer.'):I('Проверьте запрошенное изменение перед подтверждением.','Review the requested change before approving.')));
    if(input.cwd)card.appendChild(node('div','permission-path',I('Папка: ','Folder: ')+input.cwd));
    card.appendChild(node('pre','permission-preview no-i18n',String(command||file||toolName)));
    const details=node('details','permission-details'),summary=node('summary','',I('Подробности запроса','Request details'));details.append(summary,node('pre','permission-preview no-i18n',JSON.stringify(input,null,2)));card.appendChild(details);
    let settled=false;const done=value=>{if(settled)return;settled=true;observer.disconnect();signal?.removeEventListener('abort',cancel);api.hideModalShell(shell);setTimeout(()=>shell.remove(),550);resolve(value)};const cancel=()=>done(false);const observer=new MutationObserver(()=>{if(!shell.classList.contains('is-visible'))done(false)});
    shell.addEventListener('keydown',e=>{if(e.key==='Escape'){e.preventDefault();e.stopImmediatePropagation();done(false)}},true);signal?.addEventListener('abort',cancel,{once:true});const actions=node('div','buttons permission-actions');card.appendChild(actions);button(I('Отклонить','Decline'),()=>done(false),actions);button(I('Разрешить один раз','Allow once'),()=>done(true),actions);document.body.appendChild(shell);api.showModalShell(shell);observer.observe(shell,{attributes:true,attributeFilter:['class']});if(signal?.aborted)done(false);
  });}

  async function runAgent(key,model,chat,signal,placeholder,mode='Agent',onUpdate=api.renderMessages,extraSystem='',reasoningEffort=api.selectedModelEffort(key.provider,model)){
    if(!await ensureWorkspace(chat))throw new DOMException('Aborted','AbortError');
    const access=accessFor(chat);
    await window.dictatorObsidian?.prepareContext(chat,signal);
    const system=api.assembleInstructions(chat,[mode==='Plan'?I('Только анализ и план. Не изменяй файлы и не выполняй команды.','Analyze and plan only; do not modify files or execute commands.'):'',window.dictatorObsidian?.officialGuide()||'',extraSystem].filter(Boolean).join('\n'));
    const messages=chat.messages.filter(m=>m!==placeholder&&!m.transportError&&m.model!=='System'&&!m.approval).map(m=>({role:m.role,content:m.content}));
    const hash=async text=>Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',new TextEncoder().encode(text)))).map(x=>x.toString(16).padStart(2,'0')).join('');
    const signature=await hash(system+'\n'+root(chat)+'\n'+model+'\n'+mode+'\n'+access),prefix=await hash(JSON.stringify(messages.slice(0,-1)));
    const saved=chat.codexSession,sessionId=key.subscription==='openai'&&saved?.signature===signature&&saved?.history===prefix?saved.id:'';
    const result=await request('start',{sessionId,kind:key.subscription==='anthropic'?'claude':'codex',root:root(chat),model,system,messages,mode,access,...(reasoningEffort?{reasoning:reasoningEffort}:{})});const id=result.id;let previous='';
    const imageRequested=!!placeholder?.imagePending;
    let stopping;
    const cancel=()=>stopping ||= request('stop',{id}).catch(()=>{});
    signal?.addEventListener('abort',cancel,{once:true});
    if(signal?.aborted){await cancel();throw new DOMException('Aborted','AbortError');}
    try {
      activeAgents++;
      updateCounter();
      const planner = key.subscription === 'anthropic' ? 'Claude Code' : 'Codex';
      log(planner+' · '+model+' · '+root(chat));
      for (;;) {
        signal?.throwIfAborted();
        const update = await request('poll?id='+encodeURIComponent(id));
        const trace = update.trace || [];
        const actions = trace.map(label => label.split(':',1)[0])
          .filter(name => !['reasoning','agentMessage','userMessage','plan','contextCompaction','step_start'].includes(name))
          .slice(-30).map(name => ({name}));
        const reasoningSummary = String(update.reasoningSummary || '');
        const phase = update.status === 'installing' ? I('Установка агента', 'Installing agent') :
          update.approval ? I('Ожидает подтверждения', 'Waiting for approval') : '';
        const images=(Array.isArray(update.generatedImages)?update.generatedImages:[])
          .map(path=>api.chatImageRef(path)).filter(ref=>ref?.kind==='file');
        const imagePending=!!update.imagePending || (imageRequested && !images.length);
        const visible = JSON.stringify([update.text, reasoningSummary, trace, phase, images, imagePending]);
        if (placeholder && previous !== visible) {
          placeholder.content = update.text || '';
          placeholder.reasoningSummary = reasoningSummary;
          placeholder.actions = actions;
          placeholder.progress = phase;
          placeholder.images=images;
          placeholder.imagePending=imagePending;
          onUpdate();
        }
        if (previous !== visible && trace.length) log(trace.join('\n'));
        previous = visible;
        if (update.approval) {
          const allowed = await permission(update.approval.tool,update.approval.input,signal);
          signal?.throwIfAborted();
          await request('answer',{id,requestId:update.approval.id,allow:allowed});
        }
        if (update.status === 'completed') {
          const usage = update.usage || {};
          const resumed=sessionId && sessionId===update.sessionId;
          const baseline=resumed?saved.usage:null;
          if (key.subscription === 'openai' && update.sessionId) {
            chat.codexSession = {id:update.sessionId,signature,usage,history:await hash(JSON.stringify([...messages,{role:'assistant',content:update.text||I('Готово','Done')}]))};
          }
          const input=(usage.input_tokens || 0)-(baseline?.input_tokens || 0)+(usage.cache_read_input_tokens || 0)+(usage.cache_creation_input_tokens || 0);
          const output=(usage.output_tokens || 0)-(baseline?.output_tokens || 0);
          const cached=usage.cache_read_input_tokens ?? (Number.isFinite(usage.cached_tokens) && (!resumed || Number.isFinite(baseline?.cached_tokens))
            ? usage.cached_tokens-(baseline?.cached_tokens || 0) : undefined);
          const missing=usage.input_tokens==null || usage.output_tokens==null || (resumed && baseline?.input_tokens==null);
          return {text:update.text||I('Готово','Done'),reasoningSummary,actions,images,rateLimits:update.rateLimits,
            usage:missing || input<0 || output<0 ? null : {promptTokens:input,completionTokens:output,totalTokens:input+output,cachedTokens:cached,estimated:false},
            trace:{planner,workers:trace.map(label=>({label,ok:true}))}};
        }
        if (['error','stopped'].includes(update.status)) throw Error(localError(update.error)||I('Агент остановлен','Agent stopped'));
        await new Promise(resolve=>setTimeout(resolve,300));
      }
    } finally {
      signal?.removeEventListener('abort',cancel);
      if (stopping) await stopping;
      activeAgents = Math.max(0,activeAgents-1);
      updateCounter();
    }
  }
  async function runTeam(key,model,chat,signal,placeholder,mode,options={}){
    const count=Math.max(1,Math.min(64,Number(options.count)||1)),base=chat.messages.filter(m=>m!==placeholder),reports=new Array(count),traces=new Array(count);
    const roles=options.roles||[],direct=options.direct||[];let next=0,done=0;
    const work=async()=>{while(next<count){const index=next++,role=roles[index%Math.max(1,roles.length)],assignment=direct[index];
      const instruction=assignment?.prompt||role?.prompt||I('Проанализируй задачу независимо. Найди ограничения, риски и конкретные шаги реализации.','Analyze the task independently. Identify constraints, risks and concrete implementation steps.');
      const worker={...chat,messages:[...base,{role:'user',content:I('Задача аналитика ','Analyst task ')+(index+1)+'/'+count+': '+instruction+'\n'+I('Только анализ, без изменения файлов.','Analysis only; do not modify files.')}]};
      try{const response=await runAgent(key,model,worker,signal,null,'Plan');reports[index]=response.text;traces[index]={label:(role?.label||I('Аналитик','Analyst'))+' '+(index+1),ok:true};}
      catch(error){if(signal?.aborted)throw error;reports[index]=I('Ошибка: ','Error: ')+error.message;traces[index]={label:I('Аналитик ','Analyst ')+(index+1),ok:false};}
      done++;if(placeholder){placeholder.progress=I('Анализ завершён: ','Analysis completed: ')+done+'/'+count;placeholder.agent={planner:model,workers:traces.filter(Boolean)};api.renderMessages();}
    }};
    await Promise.all(Array.from({length:Math.min(3,count)},work));if(signal?.aborted)throw new DOMException('Aborted','AbortError');
    if(!traces.some(t=>t?.ok))throw Error(I('Ни один аналитик не завершил запрос. Проверьте подписку и лимиты.','No analyst completed the request. Check the subscription and limits.'));
    const execution={...chat,messages:[...base,{role:'user',content:I('Результаты запрошенных аналитиков:\n','Requested analyst reports:\n')+reports.map((text,i)=>(i+1)+'. '+text).join('\n\n')+'\n\n'+I('Выполни исходную задачу, соблюдая инструкции пользователя.','Complete the original task and follow the user instructions.')}]};
    const final=await runAgent(key,model,execution,signal,placeholder,mode);final.trace={planner:model,workers:[...traces.filter(Boolean),...(final.trace?.workers||[])]};return final;
  }
  function isBusy(chatId){return tabs.some(t=>t.busy&&t.busyChatId===chatId)}
  function updateCounter(){toggle.textContent='▥'+(activeAgents?' '+activeAgents:'');toggle.title=I('Рабочая панель','Workspace panel')+(activeAgents?' · '+activeAgents:'');}
  function syncLocale(){window.dictatorObsidian?.syncLocale();updateAccess();if(locale!==state.lang){locale=state.lang;grip.setAttribute('aria-label',I('Ширина рабочей панели','Workspace panel width'));closeAccess();updateAccess();updateCounter();dock.setAttribute('aria-label',I('Рабочая панель','Workspace panel'));if(open)render();}}
  function refreshTitles(){let redraw=false;for(const t of tabs){if(t.kind==='chat'&&t.chatId&&!state.chats.some(c=>c.id===t.chatId)){t.controller?.abort();t.chatId=null;redraw=true;}if(t.tabButton?.isConnected&&t.tabButton.textContent!==title(t))t.tabButton.textContent=title(t);}if(redraw&&open)render();}
  function openChat(chatId){add('chat',chatId)}
  document.addEventListener('keydown',e=>{if(e.ctrlKey&&e.altKey&&['r','t','b','p'].includes(e.key.toLowerCase())){e.preventDefault();const kind={r:'overview',t:'terminal',b:'browser',p:'file'}[e.key.toLowerCase()];add(kind)}if(e.key==='Escape'&&secondaryModelMenu){closeSecondaryModels();e.stopPropagation();}else if(e.key==='Escape'&&open&&!document.body.classList.contains('modal-locked'))setOpen(false)});
  window.addEventListener('beforeunload',()=>{for(const t of [...tabs,...externalTerminals]){t.controller?.abort();if(t.runtimeId)fetch('/api/runtime/stop',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({id:t.runtimeId}),keepalive:true}).catch(()=>{})}});
  return {hasTransientWork:()=>Boolean(activeAgents||externalTerminals.size||tabs.some(t=>t.kind!=='overview')||ultraBrowser),openNotes:()=>{const t=tabs.find(t=>t.kind==='notes');if(t){active=t.id;setOpen(true);return t;}return add('notes');},runAgent,runTeam,mountTerminal,mountBrowser,isBusy,refreshChatSend,refreshChatMessages:chatId=>{for(const t of tabs)if(t.kind==='chat'&&t.chatId===chatId)paintChat(t)},permission,accessFor,ensureWorkspace,syncLocale,refreshTitles,openChat,open:()=>setOpen(true),close:()=>setOpen(false),refresh:render,tabs,add,root};
};
