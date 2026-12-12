// Copy a closed native profile into a locked Python profile.
import {createHash, randomUUID} from 'node:crypto';
import {createReadStream, createWriteStream} from 'node:fs';
import fs from 'node:fs/promises';
import path from 'node:path';
import {pipeline} from 'node:stream/promises';

const hash = value => createHash('sha256').update(value).digest('hex');
const object = value => value && typeof value === 'object' && !Array.isArray(value);
const exists = file => fs.lstat(file).catch(error => {if (error.code !== 'ENOENT') throw error;});
const validID = value => typeof value === 'string' && /^[a-zA-Z0-9_-]{1,128}$/.test(value)
  && !['__proto__', 'constructor', 'prototype'].includes(value);
const pathKey = file => process.platform === 'win32' ? path.normalize(file).toLowerCase() : path.normalize(file);
const sameFile = (row, file) => typeof row.file === 'string' && pathKey(row.file) === pathKey(file);

function within(root, candidate) {
  const relative = path.relative(root, candidate);
  return relative === '' || !path.isAbsolute(relative) && relative !== '..' && !relative.startsWith('..' + path.sep);
}

async function readManaged(file, fallback) {
  const info = await exists(file);
  if (!info) return fallback;
  if (!info.isFile()) throw Error('Invalid Umeko profile file: ' + path.basename(file));
  return JSON.parse(await fs.readFile(file, 'utf8'));
}

async function atomicWrite(file, write) {
  const temp = path.join(path.dirname(file), '.cpp-migration-' + randomUUID());
  try {
    await write(temp);
    await fs.rename(temp, file);
  } finally { await fs.rm(temp, {force:true}); }
}

const writeJSON = (file, data) => atomicWrite(file,
  temp => fs.writeFile(temp, JSON.stringify(data), {flag:'wx', mode:0o600}));

async function directory(root, ...relative) {
  for (const part of relative) {
    root = path.join(root, part);
    try {await fs.mkdir(root, {mode:0o700});} catch (error) {if (error.code !== 'EEXIST') throw error;}
    if (!(await fs.lstat(root)).isDirectory()) throw Error('Linked migration directory: ' + root);
  }
  return root;
}

async function* transcripts(root) {
  const info = await exists(root);
  if (!info) return;
  if (!info.isDirectory()) throw Error('Invalid native conversation directory');
  for (const entry of await fs.readdir(root, {withFileTypes:true})) {
    const file = path.join(root, entry.name);
    if (entry.isDirectory()) yield* transcripts(file);
    else if (entry.isFile() && entry.name.endsWith('.jsonl')) yield file;
  }
}

async function readHeader(file) {
  const input = await fs.open(file, 'r');
  try {
    const buffer = Buffer.alloc(64 * 1024);
    const {bytesRead} = await input.read(buffer);
    const end = buffer.subarray(0, bytesRead).indexOf(10);
    let header;
    try { header = end < 0 ? null : JSON.parse(buffer.toString('utf8', 0, end)); } catch { return null; }
    return header?.type === 'session' && validID(header.id) ? {header, offset:end + 1} : null;
  } finally { await input.close(); }
}

function settingsFromCpp(cpp, python) {
  const settings = {...python};
  for (const key of ['fontFamily','workspace','activeProject','dark','theme','character','selectedProvider','selectedModel'])
    if (!Object.hasOwn(settings,key) && ['string','boolean'].includes(typeof cpp[key])) settings[key] = cpp[key];
  for (const [group, keys] of Object.entries({
    ui:['language','fontScale','sidebarWidth','sidebarCollapsed','lineSpacing'],
    desktop:['autoOpenSubmissions','webDisplay','chatWidthHints'],
    agent:['maxTokens','maxContextImages','outputLimitDefaultVersion','instructions','autoCompaction','safeMode','toolPermissionMode'],
  })) {
    const from = object(cpp[group]) ? cpp[group] : {};
    const to = object(python[group]) ? python[group] : {};
    settings[group] = {...Object.fromEntries(keys.filter(key => Object.hasOwn(from,key) &&
      ['string','number','boolean'].includes(typeof from[key])).map(key => [key,from[key]])), ...to};
  }
  const oldProviders = Array.isArray(cpp.providers) ? cpp.providers : [];
  const providers = Array.isArray(python.providers) ? [...python.providers] : [];
  for (const provider of oldProviders) {
    if (validID(provider?.id) && typeof provider.baseUrl === 'string' && !providers.some(row => row.id === provider.id)) {
      const {id,name,api,baseUrl,models} = provider;
      providers.push({id,name,api,baseUrl,models:Array.isArray(models) ? models.map(model =>
        Object.fromEntries(Object.entries(model || {}).filter(([key]) =>
          ['upstream','alias','label','vision','reasoning','contextWindow','maxTokens','maxOutputTokens','capabilities'].includes(key)))) : [],key:''});
    }
  }
  settings.providers = providers;
  const projects = Array.isArray(python.projects) ? [...python.projects] : [];
  for (const project of Array.isArray(cpp.projects) ? cpp.projects : []) {
    if (!path.isAbsolute(project?.path || '') || project.remotePath) continue;
    if (!projects.some(row => row.path && pathKey(row.path) === pathKey(project.path))) {
      const {id,name,path,pinned,archived} = project;
      projects.push({id,name,path,pinned,archived});
    }
  }
  settings.projects = projects;
  settings.sessionMeta = {...python.sessionMeta};
  return settings;
}

// Keep the existing Python copy on an ID collision and give a distinct native
// transcript a stable ID. The same source can be retried after interruption.
export async function migrateCppProfile(source, target, installDir) {
  [source,target,installDir] = await Promise.all([source,target,installDir].map(file => fs.realpath(file)));
  if (within(source,target) || within(target,source) || within(installDir,target) || within(target,installDir)
      || within(installDir,source) || within(source,installDir))
    throw Error('Installation and both data directories must be separate');
  const oldSettings = await readManaged(path.join(source,'settings.json'), {});
  const currentSettings = await readManaged(path.join(target,'settings.json'), {});
  const oldSessions = await readManaged(path.join(source,'sessions.json'), []);
  const currentSessions = await readManaged(path.join(target,'sessions.json'), []);
  if (![oldSettings,currentSettings].every(object) || ![oldSessions,currentSessions].every(Array.isArray))
    throw Error('Invalid Umeko profile');
  const settings = settingsFromCpp(oldSettings,currentSettings);
  const sourceKey = hash(source).slice(0,24);
  const piRoot = path.join(source,'pi','sessions');
  const sourceFiles = new Map();
  const sourcePaths = new Map();
  if (await exists(path.join(source,'pi'))) {
    if (!(await fs.lstat(path.join(source,'pi'))).isDirectory()) throw Error('Invalid native Pi directory');
    for await (const file of transcripts(piRoot)) {
      const data = await readHeader(file);
      if (data) {
        sourceFiles.set(data.header.id,{file,...data});
        sourcePaths.set(pathKey(file),data.header.id);
      }
    }
  }
  const nativeRows = new Map(oldSessions.filter(row => validID(row?.id)).map(row => [row.id,row]));
  for (const [id,{header}] of sourceFiles)
    if (!nativeRows.has(id)) nativeRows.set(id,{id,workspace:header.cwd || '',title:''});

  const occupied = new Map(currentSessions.filter(row => validID(row?.id)).map(row => [row.id,row]));
  const pythonPi = await directory(target,'pi','sessions');
  for await (const file of transcripts(pythonPi)) {
    const data = await readHeader(file);
    if (data && !occupied.has(data.header.id)) occupied.set(data.header.id,{file});
  }
  const migratedPi = await directory(pythonPi,'--cpp-migration-' + sourceKey + '--');
  const destinations = new Map();
  for (const [sourceID,row] of nativeRows) {
    const dsh = row.backend === 'dsh';
    if (dsh && !/^dsh-[a-zA-Z0-9]+$/.test(sourceID)) continue;
    const candidate = id => dsh ? path.join(target,'dsh','transcripts',id+'.json') : path.join(migratedPi,id+'.jsonl');
    let id = sourceID;
    if (occupied.has(id) && !sameFile(occupied.get(id),candidate(id))) {
      const digest = hash(sourceKey + ':' + sourceID);
      id = dsh ? 'dsh-' + digest.slice(0,32) :
        `${digest.slice(0,8)}-${digest.slice(8,12)}-4${digest.slice(13,16)}-8${digest.slice(17,20)}-${digest.slice(20,32)}`;
    }
    const file = candidate(id);
    if (occupied.has(id) && !sameFile(occupied.get(id),file)) throw Error('Conflicting migrated conversation ID');
    destinations.set(sourceID,{id,file,dsh});
  }
  const sessions = [...currentSessions];
  for (const [sourceID,row] of nativeRows) {
    const destination = destinations.get(sourceID);
    if (!destination) continue;
    const {id,file,dsh} = destination;
    if (sessions.some(session => session.id === id)) continue;
    const transcript = sourceFiles.get(sourceID);
    let hasFile = false;
    if (dsh) {
      const sourceDSH = path.join(source,'dsh','transcripts');
      const sourceFile = path.join(sourceDSH,sourceID+'.json');
      if ((await exists(path.join(source,'dsh')))?.isDirectory() &&
          (await exists(sourceDSH))?.isDirectory() && (await exists(sourceFile))?.isFile()) {
        await directory(target,'dsh','transcripts');
        if (!await exists(file)) await atomicWrite(file,temp => fs.copyFile(sourceFile,temp));
        hasFile = true;
      }
    } else if (transcript) {
      const header = {...transcript.header,id};
      if (typeof header.parentSession === 'string') {
        const parentFile = path.resolve(path.dirname(transcript.file),header.parentSession);
        // Earlier stores may use a drive alias or a Windows 8.3 component.
        const knownID = sourcePaths.get(pathKey(parentFile));
        const canonical = knownID ? '' : await fs.realpath(parentFile).catch(() => '');
        const parent = destinations.get(knownID || (canonical && sourcePaths.get(pathKey(canonical))));
        if (parent) header.parentSession = parent.file;
        else delete header.parentSession;
      }
      if (!await exists(file)) await atomicWrite(file,async temp => {
        await fs.writeFile(temp,JSON.stringify(header)+'\n',{flag:'wx',mode:0o600});
        if ((await fs.stat(transcript.file)).size > transcript.offset)
          await pipeline(createReadStream(transcript.file,{start:transcript.offset}),createWriteStream(temp,{flags:'a'}));
      });
      hasFile = true;
    }
    if (!hasFile && (row.file || dsh)) continue;
    const {title,model,provider,history,messages,updated} = row;
    sessions.push({id,title:title || '',model,provider,history,messages,updated,
      workspace:row.workspace || transcript?.header.cwd || '',file:hasFile ? file : '',backend:dsh ? 'dsh' : 'pi'});
    const meta = oldSettings.sessionMeta?.[sourceID] || {};
    const {pinned,archived,unread,lastTurn,reasoningEffort} = meta;
    settings.sessionMeta[id] = {pinned,archived,unread,lastTurn,reasoningEffort};
  }
  await writeJSON(path.join(target,'settings.json'),settings);
  await writeJSON(path.join(target,'sessions.json'),sessions);
}
