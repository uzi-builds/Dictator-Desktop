'use strict';

const http = require('http');
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');
const readline = require('node:readline');
const { spawn, execFile } = require('child_process');

function parseArgs(argv) {
  const out = { port: 4196, host: '127.0.0.1', project: process.cwd(), dataDir: '' };
  for (let i = 2; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--port' && i + 1 < argv.length) out.port = parseInt(argv[++i], 10) || 4196;
    else if (a === '--host' && i + 1 < argv.length) out.host = argv[++i];
    else if (a === '--project' && i + 1 < argv.length) out.project = argv[++i];
    else if (a === '--data-dir' && i + 1 < argv.length) out.dataDir = argv[++i];
  }
  return out;
}

const args = parseArgs(process.argv);
const ROOT_DIR = __dirname;
const DATA_DIR = args.dataDir || path.join(ROOT_DIR, 'data');
const SESSIONS_FILE = path.join(DATA_DIR, 'sessions.json');
fs.mkdirSync(DATA_DIR, { recursive: true });

function resolveAgyBin() {
  const candidates = [];
  if (process.env.AGY_BIN) candidates.push(process.env.AGY_BIN);
  if (process.env.LOCALAPPDATA) candidates.push(path.join(process.env.LOCALAPPDATA,'agy','bin','agy.exe'));
  if (process.env.GEMINI_HOME) candidates.push(path.join(process.env.GEMINI_HOME,'bin','agy.exe'));
  const home = process.env.USERPROFILE || process.env.HOME || '';
  if (home) {
    candidates.push(path.join(home, '.gemini', 'bin', 'agy.exe'));
    candidates.push(path.join(home, '.local', 'bin', 'agy.exe'));
    candidates.push(path.join(home, '.gemini', 'bin', 'agy'));
  }
  const localApp = process.env.LOCALAPPDATA || '';
  if (localApp) {
    candidates.push(path.join(localApp, 'Programs', 'antigravity', 'bin', 'agy.exe'));
  }
  for (const c of candidates) {
    try {
      if (c && fs.existsSync(c)) return c;
    } catch (_) {}
  }
  return 'agy';
}

const AGY_BIN = resolveAgyBin();

const DEFAULT_MODELS = [
  { id: 'gemini-4-hydrogen-low', name: 'Gemini 4 Hydrogen (Low)' },
  { id: 'gemini-4-hydrogen-medium', name: 'Gemini 4 Hydrogen (Medium)' },
  { id: 'gemini-4-hydrogen-high', name: 'Gemini 4 Hydrogen (High)' },
  { id: 'gemini-4-hydrogen-xhigh', name: 'Gemini 4 Hydrogen (XHigh)' }
];

let cachedVersion = '';
let cachedModels = null;
let cachedModelsAt = 0;
let cachedUsage = null;
let cachedUsageAt = 0;

// In-memory store persisted to sessions.json
const sessions = new Map();
const runtime = new Map(); // sid -> { status, proc, queue, aborting }

function loadSessions() {
  try {
    if (!fs.existsSync(SESSIONS_FILE)) return;
    const raw = fs.readFileSync(SESSIONS_FILE, 'utf8');
    const arr = JSON.parse(raw);
    if (!Array.isArray(arr)) return;
    for (const s of arr) {
      if (s && s.id) {
        sessions.set(s.id, {
          id: s.id,
          title: s.title || 'Antigravity',
          agConversationId: s.agConversationId || '',
          directory: s.directory || args.project,
          model: s.model || { providerID: 'antigravity', id: 'gemini-4-hydrogen-low' },
          agent: s.agent || 'build',
          tokens: s.tokens || { input: 0, output: 0, reasoning: 0 },
          time: s.time || { created: Date.now(), updated: Date.now() },
          messages: Array.isArray(s.messages) ? s.messages : []
        });
      }
    }
  } catch (_) {}
}

let saveTimer = null;
function scheduleSaveSessions() {
  if (saveTimer) return;
  saveTimer = setTimeout(() => {
    saveTimer = null;
    try {
      const list = Array.from(sessions.values())
        .sort((a, b) => (b.time?.updated || 0) - (a.time?.updated || 0))
        .slice(0, 80);
      const tmp = SESSIONS_FILE + '.tmp';
      fs.writeFileSync(tmp, JSON.stringify(list), 'utf8');
      fs.renameSync(tmp, SESSIONS_FILE);
    } catch (_) {}
  }, 200);
}

loadSessions();

function execAgy(cliArgs, timeoutMs = 15000) {
  return new Promise((resolve, reject) => {
    let proc;
    try {
      proc = spawn(AGY_BIN, cliArgs, {
        windowsHide: true,
        stdio: ['ignore', 'pipe', 'pipe']
      });
    } catch (err) {
      reject(err);
      return;
    }

    let stdout = '';
    let stderr = '';
    let settled = false;
    const finish = (err, exitCode) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      try { proc.stdout && proc.stdout.destroy(); } catch (_) {}
      try { proc.stderr && proc.stderr.destroy(); } catch (_) {}
      if (err) {
        reject(err);
        return;
      }
      if (exitCode !== 0) {
        const msg = (stderr || stdout || (`agy exited with code ${exitCode}`)).trim();
        reject(new Error(msg));
        return;
      }
      resolve({ stdout, stderr });
    };

    const timer = setTimeout(() => {
      killProcTree(proc);
      finish(new Error('agy command timed out'));
    }, timeoutMs);

    proc.stdout.on('data', (c) => {
      if (stdout.length < 4 * 1024 * 1024) stdout += c.toString('utf8');
    });
    proc.stderr.on('data', (c) => {
      if (stderr.length < 1024 * 1024) stderr += c.toString('utf8');
    });
    proc.on('error', (err) => finish(err));
    // Resolve on 'exit' (not 'close') after a brief flush so detached
    // background grandchildren (e.g. agy --bg-updater) cannot keep stdio open.
    proc.on('exit', (code) => {
      setTimeout(() => finish(null, code), 60);
    });
    proc.on('close', (code) => finish(null, code));
  });
}

async function getVersion() {
  if (cachedVersion) return cachedVersion;
  try {
    const res = await execAgy(['--version'], 6000);
    cachedVersion = res.stdout.trim().split(/\r?\n/)[0] || '1.5';
  } catch (_) {
    cachedVersion = 'cli';
  }
  return cachedVersion;
}

async function getModels(force = false) {
  const now = Date.now();
  if (!force && cachedModels && now - cachedModelsAt < 5 * 60 * 1000) {
    return cachedModels;
  }
  try {
    const res = await execAgy(['models'], 15000);
    const parsed = [];
    for (const line of res.stdout.split(/\r?\n/)) {
      const trimmed = line.trim();
      if (!trimmed || /^fetching/i.test(trimmed)) continue;
      const m = trimmed.match(/^([a-z0-9][a-z0-9._-]+)\s+(.+)$/i);
      if (m) {
        parsed.push({ id: m[1].trim(), name: m[2].trim() });
      }
    }
    if (parsed.length > 0) {
      cachedModels = parsed;
      cachedModelsAt = now;
      return cachedModels;
    }
  } catch (_) {}
  if (!cachedModels) cachedModels = DEFAULT_MODELS;
  return cachedModels;
}

async function getUsage(force = false) {
  const now = Date.now();
  if (!force && cachedUsage && now - cachedUsageAt < 60 * 1000) {
    return cachedUsage;
  }
  try {
    const res = await execAgy(['usage', '--output-format', 'json'], 15000);
    const data = JSON.parse(res.stdout.trim());
    cachedUsage = data;
    cachedUsageAt = now;
    return data;
  } catch (e) {
    return { status: 'ERROR', error: e.message };
  }
}

function getRuntime(sid) {
  let rt = runtime.get(sid);
  if (!rt) {
    rt = { status: { type: 'idle' }, proc: null, queue: [], aborting: false };
    runtime.set(sid, rt);
  }
  return rt;
}

function sessionSummary(s) {
  return {
    id: s.id,
    title: s.title,
    parentID: null,
    agConversationId: s.agConversationId || '',
    directory: s.directory || args.project,
    model: s.model,
    agent: s.agent || 'build',
    tokens: s.tokens || { input: 0, output: 0, reasoning: 0 },
    time: s.time
  };
}

function summarizeToolTitle(toolName, params) {
  if (!params || typeof params !== 'object') return '';
  return String(
    params.CommandLine || params.command || params.Path || params.path ||
    params.FilePath || params.filePath || params.TargetFile || params.Query ||
    params.query || params.Url || params.url || params.Description || ''
  ).replace(/\s+/g, ' ').trim().slice(0, 160);
}

function killProcTree(proc) {
  if (!proc || !proc.pid) return;
  if (process.platform === 'win32') {
    execFile('taskkill.exe', ['/PID', String(proc.pid), '/T', '/F'], { windowsHide: true }, () => {});
  } else {
    try { proc.kill('SIGTERM'); } catch (_) {}
  }
}

function visionPrompt(parts) {
  return parts.filter(part=>part?.type==='file').slice(0,6).map(part=>{
    const image=/^data:(image\/(?:png|jpeg|webp|gif));base64,([A-Za-z0-9+/=]+)$/i.exec(part.url || '');
    if (!image || image[2].length>Math.ceil(16*1024*1024*4/3)) {
      throw new Error('Antigravity: не удалось прочитать прикреплённое изображение.');
    }
    return {type:'image',mimeType:image[1],data:image[2]};
  });
}

async function runVisionTurn(session, item, assistant, textPart, text, cwd) {
  const rt=getRuntime(session.id);
  const images=visionPrompt(item.parts);
  const proc=spawn(AGY_BIN,['acp','--sandbox'],{
    cwd,windowsHide:true,stdio:['pipe','pipe','ignore']
  });
  rt.proc=proc;
  const lines=readline.createInterface({input:proc.stdout});
  const requests=new Map();
  let nextId=0;
  let failure=null;
  function fail(error) {
    failure=error;
    for (const request of requests.values()) request.reject(error);
    requests.clear();
  }
  proc.on('error',fail);
  proc.stdin.on('error',fail);
  proc.on('close',()=>fail(new Error('Antigravity ACP завершился до получения ответа.')));
  const send=message=>proc.stdin.write(JSON.stringify({jsonrpc:'2.0',...message})+'\n');
  function request(method,params) {
    return new Promise((resolve,reject)=>{
      if (failure) { reject(failure); return; }
      const id=++nextId;
      requests.set(id,{resolve,reject});
      send({id,method,params});
    });
  }
  lines.on('line',line=>{
    let message;
    try { message=JSON.parse(line); } catch (_) { return; }
    if (message.method && message.id!=null) {
      if (message.method==='session/request_permission') {
        send({id:message.id,result:{outcome:{outcome:'cancelled'}}});
      } else {
        send({id:message.id,error:{code:-32601,message:'Method not supported'}});
      }
      return;
    }
    if (message.method==='session/update') {
      const update=message.params?.update;
      const content=update?.content;
      if (update?.sessionUpdate==='agent_message_chunk' && content?.type==='text') textPart.text+=content.text || '';
      if (update?.sessionUpdate==='agent_message_chunk' && content?.type==='image' &&
          /^image\/(?:png|jpeg|webp|gif)$/i.test(content.mimeType || '') && content.data) {
        assistant.parts.push({type:'file',mime:content.mimeType,url:'data:'+content.mimeType+';base64,'+content.data});
      }
      return;
    }
    const pending=requests.get(message.id);
    if (!pending) return;
    requests.delete(message.id);
    if (message.error) {
      const error=new Error(message.error.message || 'Ошибка Antigravity ACP');
      error.code=message.error.code;
      pending.reject(error);
    } else {
      pending.resolve(message.result);
    }
  });
  const timer=setTimeout(()=>{
    fail(new Error('Истекло время ожидания ответа Antigravity.'));
    killProcTree(proc);
  },300000);
  try {
    const capabilities=await request('initialize',{protocolVersion:1,clientCapabilities:{}});
    if (images.length && !capabilities?.agentCapabilities?.promptCapabilities?.image) {
      throw new Error('Установленная версия Antigravity CLI не поддерживает вложения изображений через ACP.');
    }
    let resumed=false;
    if (session.acpSessionId) {
      try {
        await request('session/resume',{sessionId:session.acpSessionId,cwd,mcpServers:[]});
        resumed=true;
      } catch (error) {
        if (error.code!==-32002) throw error;
      }
    }
    if (!resumed) {
      const created=await request('session/new',{cwd,mcpServers:[]});
      if (!created?.sessionId) throw new Error('Antigravity ACP не создал сессию.');
      session.acpSessionId=created.sessionId;
    }
    const sessionId=session.acpSessionId;
    await request('session/set_mode',{sessionId,modeId:'plan'});
    if (session.model?.id) await request('session/set_model',{sessionId,modelId:session.model.id});
    const history=resumed?'':session.messages.slice(-14,-2).map(message=>{
      const content=message.parts.filter(part=>part.type==='text').map(part=>part.text).join('\n');
      return message.info.role+': '+content;
    }).join('\n\n');
    const promptText=[item.system,history,text].filter(Boolean).join('\n\n') || 'Опиши прикреплённые изображения.';
    await request('session/prompt',{sessionId,prompt:[{type:'text',text:promptText},...images]});
    if (!textPart.text && assistant.parts.length===1 && !rt.aborting) {
      throw new Error('Antigravity не вернул ответ.');
    }
  } finally {
    clearTimeout(timer);
    lines.close();
    proc.stdin.end();
    if (proc.exitCode===null && !proc.killed) proc.kill();
  }
}

function runTurn(session, item) {
  return new Promise((resolve) => {
    const rt = getRuntime(session.id);
    rt.status = { type: 'busy' };
    rt.aborting = false;

    const userMsgId = item.messageID || ('msg_' + Date.now().toString(36) + Math.random().toString(36).slice(2, 7));
    const assistantMsgId = 'msg_' + (Date.now() + 1).toString(36) + Math.random().toString(36).slice(2, 7);
    const now = Date.now();

    const textInput = (item.parts || [])
      .filter(p => p && p.type === 'text' && p.text)
      .map(p => p.text)
      .join('\n')
      .trim();

    if (item.model && item.model.modelID) {
      session.model = { providerID: 'antigravity', id: item.model.modelID };
    }
    if (item.agent) session.agent = item.agent;

    const userMsg = {
      info: { id: userMsgId, role: 'user', time: { created: now } },
      parts: [{ type: 'text', text: textInput }]
    };
    const assistantMsg = {
      info: {
        id: assistantMsgId,
        role: 'assistant',
        parentID: userMsgId,
        time: { created: now + 1 },
        tokens: { input: 0, output: 0, total: 0, reasoning: 0 }
      },
      parts: []
    };

    session.messages.push(userMsg, assistantMsg);
    session.time.updated = Date.now();
    scheduleSaveSessions();

    const textPart = { type: 'text', text: '' };
    assistantMsg.parts.push(textPart);
    const toolMap = new Map(); // step_index -> part object

    const isolatedDir=path.join(DATA_DIR,'ultracode-chat');
    const prompt=item.isolated?[item.system,textInput].filter(Boolean).join('\n\n'):textInput;
    const cliArgs = [
      '-p', prompt,
      '--output-format', 'stream-json'
    ];
    const modelId = session.model?.id;
    if (modelId) cliArgs.push('--model', modelId);
    if (session.agent === 'plan') cliArgs.push('--mode', 'plan');
    if (item.effort) cliArgs.push('--effort', String(item.effort));
    if (session.agConversationId) cliArgs.push('--conversation', session.agConversationId);

    if (item.isolated) fs.mkdirSync(isolatedDir,{recursive:true});
    const cwd=item.isolated?isolatedDir:
      (item.directory && fs.existsSync(item.directory)?item.directory:(session.directory || args.project));

    if (session.acpSessionId || item.parts.some(part=>part?.type==='file')) {
      runVisionTurn(session,item,assistantMsg,textPart,textInput,cwd).catch(error=>{
        if (!rt.aborting) assistantMsg.info.error={message:error.message};
      }).finally(()=>{
        rt.proc=null;
        rt.status={type:'idle'};
        session.time.updated=Date.now();
        scheduleSaveSessions();
        resolve();
      });
      return;
    }

    let proc;
    try {
      proc = spawn(AGY_BIN, cliArgs, {
        cwd,
        windowsHide: true,
        stdio: ['ignore', 'pipe', 'pipe']
      });
    } catch (e) {
      assistantMsg.info.error = { message: 'Не удалось запустить agy.exe: ' + e.message };
      rt.status = { type: 'idle' };
      rt.proc = null;
      session.time.updated = Date.now();
      scheduleSaveSessions();
      resolve();
      return;
    }

    rt.proc = proc;
    let buf = '';
    let stderrBuf = '';
    let gotResult = false;
    let lastAccumText = '';

    function handleLine(line) {
      const s = line.trim();
      if (!s) return;
      let ev;
      try { ev = JSON.parse(s); } catch (_) { return; }

      if (ev.event === 'init') {
        const cid = ev.conversation_id || ev.init?.conversation_id;
        if (cid) {
          session.agConversationId = cid;
          scheduleSaveSessions();
        }
        return;
      }

      if (ev.event === 'step_update' && ev.step_update) {
        const su = ev.step_update;
        if (su.conversation_id && !session.agConversationId) {
          session.agConversationId = su.conversation_id;
        }
        if (su.step_type === 'agent_response') {
          if (typeof su.text_delta === 'string' && su.text_delta.length > 0) {
            textPart.text += su.text_delta;
            lastAccumText = textPart.text;
          }
        } else if (su.step_type === 'tool') {
          const idx = su.step_index ?? ('t' + toolMap.size);
          let tp = toolMap.get(idx);
          const info = su.tool_info || {};
          const toolName = su.tool_name || info.name || 'tool';
          const stStatus = su.state === 'DONE'
            ? (info.error ? 'error' : 'completed')
            : 'running';
          const title = summarizeToolTitle(toolName, info.parameters) || (info.error?.message ? String(info.error.message).slice(0, 140) : '');
          if (!tp) {
            tp = {
              type: 'tool',
              tool: toolName,
              state: { status: stStatus, title, input: info.parameters || {} }
            };
            toolMap.set(idx, tp);
            assistantMsg.parts.splice(assistantMsg.parts.length - 1, 0, tp);
          } else {
            tp.tool = toolName;
            tp.state.status = stStatus;
            if (title) tp.state.title = title;
            if (info.parameters) tp.state.input = info.parameters;
          }
        } else if (su.step_type === 'subagent' || su.subagent_info) {
          const idx = su.step_index ?? ('s' + toolMap.size);
          const subs = Array.isArray(su.subagent_info?.subagents) ? su.subagent_info.subagents : [];
          const label = subs.map(x => x.role || x.type_name).filter(Boolean).join(', ') || 'subagent';
          let tp = toolMap.get(idx);
          const stStatus = su.state === 'DONE' ? 'completed' : 'running';
          if (!tp) {
            tp = { type: 'tool', tool: 'subagent', state: { status: stStatus, title: label } };
            toolMap.set(idx, tp);
            assistantMsg.parts.splice(assistantMsg.parts.length - 1, 0, tp);
          } else {
            tp.state.status = stStatus;
            tp.state.title = label;
          }
        }
        if (su.usage) {
          assistantMsg.info.tokens = {
            input: Number(su.usage.input_tokens) || 0,
            output: Number(su.usage.output_tokens) || 0,
            reasoning: Number(su.usage.thinking_tokens) || 0,
            total: Number(su.usage.total_tokens) || 0
          };
        }
        session.time.updated = Date.now();
        return;
      }

      if (ev.event === 'result' && ev.result) {
        gotResult = true;
        const r = ev.result;
        if (r.conversation_id) session.agConversationId = r.conversation_id;
        if (typeof r.response === 'string' && r.response.trim() && !lastAccumText.trim()) {
          textPart.text = r.response;
        }
        if (r.usage) {
          const inp = Number(r.usage.input_tokens) || 0;
          const out = Number(r.usage.output_tokens) || 0;
          const thk = Number(r.usage.thinking_tokens) || 0;
          const tot = Number(r.usage.total_tokens) || (inp + out);
          assistantMsg.info.tokens = { input: inp, output: out, reasoning: thk, total: tot };
          session.tokens = { input: inp, output: out, reasoning: thk };
        }
        if (r.status && r.status !== 'SUCCESS' && !rt.aborting) {
          assistantMsg.info.error = { message: r.error || ('Antigravity status: ' + r.status) };
        }
        session.time.updated = Date.now();
        scheduleSaveSessions();
      }
    }

    proc.stdout.on('data', (chunk) => {
      buf += chunk.toString('utf8');
      let nl;
      while ((nl = buf.indexOf('\n')) !== -1) {
        const line = buf.slice(0, nl);
        buf = buf.slice(nl + 1);
        handleLine(line);
      }
    });

    proc.stderr.on('data', (chunk) => {
      if (stderrBuf.length < 16384) stderrBuf += chunk.toString('utf8');
    });

    proc.on('error', (err) => {
      if (!rt.aborting) {
        assistantMsg.info.error = { message: err.message || 'Ошибка процесса agy' };
      }
    });

    let finished = false;
    const finalizeTurn = (code) => {
      if (finished) return;
      finished = true;
      try { proc.stdout && proc.stdout.destroy(); } catch (_) {}
      try { proc.stderr && proc.stderr.destroy(); } catch (_) {}
      if (buf.trim()) handleLine(buf);
      if (!gotResult && !rt.aborting && code !== 0 && !assistantMsg.info.error) {
        const errText = stderrBuf.trim() || ('agy.exe завершился с кодом ' + code);
        assistantMsg.info.error = { message: errText };
      }
      if (!textPart.text && !assistantMsg.info.error && assistantMsg.parts.length === 1) {
        assistantMsg.parts = [];
      }
      rt.proc = null;
      rt.status = { type: 'idle' };
      session.time.updated = Date.now();
      scheduleSaveSessions();
      resolve();
    };

    proc.on('exit', (code) => {
      setTimeout(() => finalizeTurn(code), 80);
    });
    proc.on('close', (code) => finalizeTurn(code));
  });
}

async function pumpQueue(session) {
  const rt = getRuntime(session.id);
  if (rt.status.type === 'busy') return;
  while (rt.queue.length > 0) {
    const next = rt.queue.shift();
    await runTurn(session, next);
  }
}

function sendJson(res, status, data) {
  const body = JSON.stringify(data);
  res.writeHead(status, {
    'Content-Type': 'application/json; charset=utf-8',
    'Content-Length': Buffer.byteLength(body),
    'Access-Control-Allow-Origin': '*',
    'Access-Control-Allow-Methods': 'GET, POST, DELETE, OPTIONS',
    'Access-Control-Allow-Headers': 'Content-Type',
    'Cache-Control': 'no-store'
  });
  res.end(body);
}

function readJsonBody(req) {
  return new Promise(resolve=>{
    const limit=40*1024*1024;
    const chunks=[];
    let size=0;
    req.on('data',chunk=>{
      size+=chunk.length;
      if (size<=limit) chunks.push(chunk);
    });
    req.on('end',()=>{
      if (size>limit) { resolve(null); return; }
      if (!size) { resolve({}); return; }
      try { resolve(JSON.parse(Buffer.concat(chunks).toString('utf8'))); }
      catch (_) { resolve(null); }
    });
    req.on('error',()=>resolve(null));
  });
}

const server = http.createServer(async (req, res) => {
  if (req.method === 'OPTIONS') {
    res.writeHead(204, {
      'Access-Control-Allow-Origin': '*',
      'Access-Control-Allow-Methods': 'GET, POST, DELETE, OPTIONS',
      'Access-Control-Allow-Headers': 'Content-Type'
    });
    res.end();
    return;
  }

  const u = new URL(req.url || '/', 'http://127.0.0.1');
  const pathname = u.pathname;
  const dirQuery = u.searchParams.get('directory') || '';

  if (req.method === 'GET' && pathname === '/global/health') {
    const version = await getVersion();
    sendJson(res, 200, { healthy: true, version, engine: 'antigravity', agy: AGY_BIN, imageInput: true });
    return;
  }

  if (req.method === 'GET' && pathname === '/config/providers') {
    const models = await getModels(u.searchParams.get('refresh') === '1');
    const modelMap = {};
    for (const m of models) {
      modelMap[m.id] = {
        id: m.id,
        name: m.name,
        capabilities: { output: { text: true }, toolcall: true },
        cost: { input: 0, output: 0 }
      };
    }
    sendJson(res, 200, {
      providers: [{ id: 'antigravity', name: 'Antigravity CLI', models: modelMap }]
    });
    return;
  }

  if (req.method === 'GET' && pathname === '/usage') {
    const usage = await getUsage(u.searchParams.get('refresh') === '1');
    sendJson(res, 200, usage);
    return;
  }

  if (req.method === 'GET' && pathname === '/session') {
    const list = Array.from(sessions.values())
      .sort((a, b) => (b.time?.updated || 0) - (a.time?.updated || 0))
      .map(sessionSummary);
    sendJson(res, 200, list);
    return;
  }

  if (req.method === 'POST' && pathname === '/session') {
    const body = await readJsonBody(req);
    if (!body || typeof body!=='object' || Array.isArray(body)) {
      sendJson(res,400,{error:'Invalid request body'});
      return;
    }
    const id = 'agy_' + crypto.randomBytes(6).toString('hex');
    const now = Date.now();
    const s = {
      id,
      title: String(body.title || 'Antigravity чат').slice(0, 80),
      agConversationId: '',
      directory: dirQuery || args.project,
      model: { providerID: 'antigravity', id: 'gemini-4-hydrogen-low' },
      agent: 'build',
      tokens: { input: 0, output: 0, reasoning: 0 },
      time: { created: now, updated: now },
      messages: []
    };
    sessions.set(id, s);
    scheduleSaveSessions();
    sendJson(res, 200, sessionSummary(s));
    return;
  }

  if (req.method === 'GET' && pathname === '/session/status') {
    const out = {};
    for (const [sid, rt] of runtime.entries()) {
      if (rt.status && rt.status.type !== 'idle') out[sid] = rt.status;
    }
    sendJson(res, 200, out);
    return;
  }

  const mSession = pathname.match(/^\/session\/([^/]+)$/);
  if (req.method === 'GET' && mSession) {
    const sid = decodeURIComponent(mSession[1]);
    const s = sessions.get(sid);
    if (!s) { sendJson(res, 404, { error: 'Session not found' }); return; }
    sendJson(res, 200, sessionSummary(s));
    return;
  }

  const mMessages = pathname.match(/^\/session\/([^/]+)\/message$/);
  if (req.method === 'GET' && mMessages) {
    const sid = decodeURIComponent(mMessages[1]);
    const s = sessions.get(sid);
    if (!s) { sendJson(res, 404, { error: 'Session not found' }); return; }
    const limit = Math.max(1, Math.min(200, parseInt(u.searchParams.get('limit') || '100', 10) || 100));
    sendJson(res, 200, s.messages.slice(-limit));
    return;
  }

  const mPrompt = pathname.match(/^\/session\/([^/]+)\/prompt_async$/);
  if (req.method === 'POST' && mPrompt) {
    const sid = decodeURIComponent(mPrompt[1]);
    const s = sessions.get(sid);
    if (!s) { sendJson(res, 404, { error: 'Session not found' }); return; }
    const body = await readJsonBody(req);
    if (!body || typeof body!=='object' || Array.isArray(body)) {
      sendJson(res,400,{error:'Invalid request body'});
      return;
    }
    const rt = getRuntime(sid);
    rt.queue.push({
      messageID: body.messageID,
      model: body.model,
      agent: body.agent || 'build',
      effort: body.effort || '',
      parts: Array.isArray(body.parts)?body.parts:[],
      system: typeof body.system==='string'?body.system:'',
      isolated:body.isolated===true,
      directory: dirQuery || s.directory
    });
    pumpQueue(s);
    sendJson(res, 202, { ok: true });
    return;
  }

  const mAbort = pathname.match(/^\/session\/([^/]+)\/abort$/);
  if (req.method === 'POST' && mAbort) {
    const sid = decodeURIComponent(mAbort[1]);
    const rt = getRuntime(sid);
    rt.queue = [];
    rt.aborting = true;
    if (rt.proc) killProcTree(rt.proc);
    rt.status = { type: 'idle' };
    sendJson(res, 200, { aborted: true });
    return;
  }

  sendJson(res, 404, { error: 'Not found' });
});

server.listen(args.port, args.host, () => {
  console.log(`Antigravity bridge listening on http://${args.host}:${args.port} (agy=${AGY_BIN})`);
  getVersion().catch(() => {});
  getModels().catch(() => {});
});
