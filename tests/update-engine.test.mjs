import {test} from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import {createHash} from 'node:crypto';
import {deflateRawSync, gzipSync, crc32} from 'node:zlib';
import {Readable} from 'node:stream';
import {spawn} from 'node:child_process';
import {once} from 'node:events';
import {createInterface} from 'node:readline';
import {fileURLToPath} from 'node:url';
import {selectAsset, download, install, prepare, platformKey, safeName} from '../runtime/update-engine.mjs';
import {migrateCppProfile} from '../runtime/cpp-profile-migration.mjs';

const sha = b => createHash('sha256').update(b).digest('hex');
const repo = 'umeko-desktop-cpp', version = 'v0.3.0';
const url = name => `https://github.com/umeiko/${repo}/releases/download/${version}/${name}`;
const exe = process.platform === 'win32' ? 'UmekoCpp.exe' : 'UmekoCpp';
const system = {linux:'Linux',darwin:'Darwin',win32:'Windows'}[process.platform];
const info = {version:'0.3.0',system,architecture:process.arch};

test('native profile migration retains both editions’ chats, compatible settings and original files', async t => {
  const base = await fs.mkdtemp(path.join(os.tmpdir(),'umeko-profile-upgrade-'));
  t.after(() => fs.rm(base,{recursive:true,force:true}));
  const cpp = path.join(base,'cpp'), python = path.join(base,'python'), installed = path.join(base,'install');
  const nativePi = path.join(cpp,'pi','sessions','native'), pythonPi = path.join(python,'pi','sessions','existing');
  const dsh = path.join(cpp,'dsh','transcripts');
  for (const directory of [nativePi,pythonPi,installed,dsh]) await fs.mkdir(directory,{recursive:true});
  const files = ['same','branch'].map(id => path.join(nativePi,id+'.jsonl'));
  const workspace = path.join(base,'workspace');
  const body = '{"type":"message","id":"01","message":{"role":"user","content":"用户的原始消息"}}\n';
  const nativeTranscript = id => ({type:'session',version:3,id,cwd:workspace});
  const transcript = (header, rest = body) => JSON.stringify(header)+'\n'+rest;
  await fs.writeFile(files[0],transcript(nativeTranscript('same')));
  const alias = path.join(base,'native-alias');
  await fs.symlink(nativePi,alias,process.platform === 'win32' ? 'junction' : 'dir');
  await fs.writeFile(files[1],transcript({...nativeTranscript('branch'),parentSession:path.join(alias,'same.jsonl')}));
  await fs.writeFile(path.join(dsh,'dsh-1.json'),'{"messages":[]}');
  const pythonFile = path.join(pythonPi,'same.jsonl');
  await fs.writeFile(pythonFile,transcript(nativeTranscript('same'),'{"existing":true}\n'));
  const source = {theme:'dark',ui:{language:'zh',fontScale:1.2},selectedProvider:'configured',
    providers:[{id:'configured',name:'Provider',baseUrl:'https://example.com',api:'openai',key:'native-secret',
      models:[{upstream:'model',alias:'Model'}]}],
    projects:[{id:'native-project',name:'Native project',path:workspace}],sessionMeta:{same:{archived:true}}};
  await fs.writeFile(path.join(cpp,'settings.json'),JSON.stringify(source));
  await fs.writeFile(path.join(python,'settings.json'),JSON.stringify({theme:'white',ui:{language:'en'},
    providers:[{id:'python-only',key:'existing-protected-key'}]}));
  await fs.writeFile(path.join(cpp,'sessions.json'),JSON.stringify([
    {id:'same',file:files[0],workspace,title:'Native conversation'},{id:'branch',file:files[1],workspace,title:'Branch'},
    {id:'dsh-1',backend:'dsh',workspace,title:'Legacy ACP'}]));
  await fs.writeFile(path.join(python,'sessions.json'),JSON.stringify([{id:'same',file:pythonFile,title:'Python conversation'}]));

  await migrateCppProfile(cpp,python,installed);
  await migrateCppProfile(cpp,python,installed);
  const settings = JSON.parse(await fs.readFile(path.join(python,'settings.json')));
  const sessions = JSON.parse(await fs.readFile(path.join(python,'sessions.json')));
  assert.equal(settings.theme,'white');
  assert.deepEqual(settings.ui,{language:'en',fontScale:1.2});
  assert.equal(settings.providers.find(row => row.id === 'configured').key,'');
  assert.equal(settings.providers.find(row => row.id === 'python-only').key,'existing-protected-key');
  assert.equal(settings.projects[0].path,workspace);
  assert.equal(sessions.length,4);
  assert.equal(sessions.find(row => row.id === 'same').file,pythonFile);
  const migrated = sessions.find(row => row.title === 'Native conversation');
  const branch = sessions.find(row => row.id === 'branch');
  const [head,...lines] = (await fs.readFile(migrated.file,'utf8')).split('\n');
  assert.equal(JSON.parse(head).id,migrated.id);
  assert.equal(lines.join('\n'),body);
  assert.equal(settings.sessionMeta[migrated.id].archived,true);
  assert.equal(JSON.parse((await fs.readFile(branch.file,'utf8')).split('\n')[0]).parentSession,migrated.file);
  assert.equal(sessions.find(row => row.id === 'dsh-1').backend,'dsh');
  assert.deepEqual(JSON.parse(await fs.readFile(sessions.find(row => row.id === 'dsh-1').file)),{messages:[]});
  assert.equal(await fs.readFile(files[0],'utf8'),transcript(nativeTranscript('same')));
  await assert.rejects(migrateCppProfile(cpp,python,python),/must be separate/);
});
function zip(entries) {
  const parts=[], central=[]; let offset=0;
  for (const e of entries) {
    const name=Buffer.from(e.name), raw=Buffer.from(e.raw || ''), data=deflateRawSync(raw), mode=e.mode || 0o100644;
    const h=Buffer.alloc(30); h.writeUInt32LE(0x04034b50); h.writeUInt16LE(20,4); h.writeUInt16LE(8,8);
    h.writeUInt32LE(crc32(raw),14); h.writeUInt32LE(data.length,18); h.writeUInt32LE(raw.length,22); h.writeUInt16LE(name.length,26);
    const c=Buffer.alloc(46); c.writeUInt32LE(0x02014b50); c.writeUInt16LE(0x314,4); c.writeUInt16LE(20,6); c.writeUInt16LE(8,10);
    c.writeUInt32LE(crc32(raw),16); c.writeUInt32LE(data.length,20); c.writeUInt32LE(raw.length,24); c.writeUInt16LE(name.length,28);
    c.writeUInt32LE((mode<<16)>>>0,38); c.writeUInt32LE(offset,42);
    parts.push(h,name,data); central.push(c,name); offset+=h.length+name.length+data.length;
  }
  const cd=Buffer.concat(central), end=Buffer.alloc(22); end.writeUInt32LE(0x06054b50); end.writeUInt16LE(entries.length,8); end.writeUInt16LE(entries.length,10); end.writeUInt32LE(cd.length,12); end.writeUInt32LE(offset,16);
  return Buffer.concat([...parts,cd,end]);
}
function tar(entries) {
  const parts=[];
  for (const e of entries) {
    const h=Buffer.alloc(512), raw=Buffer.from(e.raw||''); h.write(e.name,0,100);
    const oct=(n,start,length)=>h.write(n.toString(8).padStart(length-1,'0')+'\0',start,length);
    oct(e.mode||0o755,100,8); oct(0,108,8); oct(0,116,8); oct(e.target?0:raw.length,124,12); oct(0,136,12);
    h.fill(32,148,156); h[156]=(e.target?'2':'0').charCodeAt(0); if(e.target)h.write(e.target,157,100); h.write('ustar\0',257);
    oct(h.reduce((a,b)=>a+b,0),148,8); parts.push(h);
    if(!e.target)parts.push(raw,Buffer.alloc((512-raw.length%512)%512));
  }
  return gzipSync(Buffer.concat([...parts,Buffer.alloc(1024)]));
}
const entries = (extra=[]) => [
  {name:'UmekoCpp/'+exe,raw:'new app',mode:0o100755},
  {name:'UmekoCpp/build-info.json',raw:JSON.stringify(info)},
  {name:'UmekoCpp/runtime/update-engine.mjs',raw:'// updater'},
  {name:'UmekoCpp/runtime/node/'+(process.platform==='win32'?'node.exe':'bin/node'),raw:'node',mode:0o100755},
  ...extra,
];
async function fixture(t, bytes, suffix='.zip') {
  const base=await fs.mkdtemp(path.join(os.tmpdir(),'umeko-update-test-'));t.after(()=>fs.rm(base,{recursive:true,force:true}));
  const installDir=path.join(base,'installed'); await fs.mkdir(installDir); await fs.writeFile(path.join(installDir,exe),'old app');
  const archive=path.join(base,'update'+suffix);await fs.writeFile(archive,bytes);
  const child=spawn(process.execPath,['-e','']); await once(child,'exit');
  const job={installDir,executable:path.join(installDir,exe),archive,sha256:sha(bytes),version,payloadRelative:'UmekoCpp',resourceRelative:'',parentPid:child.pid};
  const jobFile=path.join(base,'job.json');await fs.writeFile(jobFile,JSON.stringify(job));await fs.writeFile(jobFile+'.commit','{}');return {base,job,jobFile};
}

test('macOS updates keep selecting ZIP when a drag-install DMG is also published', () => {
  const target = 'macos-arm64';
  const name = `UmekoCpp-${version}-${target}.zip`;
  const asset = {name,size:42,browser_download_url:url(name),digest:'sha256:'+'a'.repeat(64)};
  const dmg = {...asset,name:name.replace('.zip','.dmg'),browser_download_url:url(name.replace('.zip','.dmg'))};
  assert.equal(selectAsset([dmg,asset],repo,version,target).name,name);
});

test('select only the correct repository, stable edition, OS and architecture with checksum',()=>{
  for(const target of ['windows-x64','linux-x64','macos-arm64','macos-x64']) {
    const suffix=target.startsWith('linux')?'.tar.gz':'.zip';
    for(const r of ['umeko-desktop-cpp','umeko-desktop']) {
      const name=r===repo?`UmekoCpp-${version}-${target}${suffix}`:`Umeko-0.3.0-${target}-123abcd${suffix}`;
      const a={name,size:100,browser_download_url:`https://github.com/umeiko/${r}/releases/download/${version}/${name}`,digest:'sha256:'+'f'.repeat(64)};
      assert.equal(selectAsset([a],r,version,target).name,name);
      assert.throws(()=>selectAsset([{...a,browser_download_url:'https://evil.invalid/a'}],r,version,target));
      assert.throws(()=>selectAsset([{...a,digest:''}],r,version,target));
      assert.throws(()=>selectAsset([a,a],r,version,target));
    }
  }
});
test('download streams to a partial file and promotes only after SHA and size pass',async t=>{
  const bytes=Buffer.from('download fixture'), {base}=await fixture(t,bytes);
  const name=`UmekoCpp-${version}-${platformKey()}.zip`,asset={name,url:url(name),bytes:bytes.length,sha256:sha(bytes)};
  await download({repo,version,asset,cache:base},async()=>Readable.from([bytes.subarray(0,3),bytes.subarray(3)]));
  assert.deepEqual(await fs.readFile(path.join(base,name)),bytes);
  await fs.rm(path.join(base,name));
  await assert.rejects(download({repo,version,asset:{...asset,sha256:'0'.repeat(64)},cache:base},async()=>Readable.from([bytes])),/校验失败/);
  await assert.rejects(fs.stat(path.join(base,name)));await assert.rejects(fs.stat(path.join(base,name+'.part')));
  await assert.rejects(download({repo,version,asset:{...asset,bytes:1},cache:base},async()=>Readable.from([bytes])),/大小/);
});
test('checksum sidecar must name the selected file',async t=>{
  const bytes=Buffer.from('body'),{base}=await fixture(t,bytes),name='fixture.zip';
  const asset={name,url:url(name),bytes:4,checksumUrl:url(name+'.sha256')};
  await assert.rejects(download({repo,version,asset,cache:base},async()=>Readable.from([sha(bytes)+'  wrong.zip\n'])),/内容无效/);
  await download({repo,version,asset,cache:base},async u=>Readable.from([u.endsWith('.sha256')?sha(bytes)+'  '+name+'\n':bytes]));
  assert.deepEqual(await fs.readFile(path.join(base,name)),bytes);
});
for(const format of ['zip','tar']) test(`${format} installs a staged payload and preserves an old-version backup`,async t=>{
  const data=format==='zip'?zip(entries()):tar(entries()),{job,jobFile}=await fixture(t,data,format==='zip'?'.zip':'.tar.gz');
  await install(job,jobFile);
  assert.equal(await fs.readFile(job.executable,'utf8'),'new app');
  const result=JSON.parse(await fs.readFile(jobFile+'.result','utf8'));
  assert.equal(await fs.readFile(path.join(result.backup,exe),'utf8'),'old app');
});
test('changed archive never modifies the existing installation',async t=>{
  const {job,jobFile}=await fixture(t,zip(entries()));job.sha256='0'.repeat(64);
  await assert.rejects(install(job,jobFile),/SHA-256/);
  assert.equal(await fs.readFile(job.executable,'utf8'),'old app');
});
test('upstream collision-renamed tar downloads retain their original archive format',async t=>{
  const {job,jobFile}=await fixture(t,tar(entries()),'.tar-1.gz');
  job.archiveName='UmekoCpp-v0.3.0-linux-x64.tar.gz';
  await install(job,jobFile);
  assert.equal(await fs.readFile(job.executable,'utf8'),'new app');
});
test('minimal release tags install only the matching minimal edition',async t=>{
  for (const edition of ['minimal','standard']) {
    const files=entries().map(e=>e.name.endsWith('build-info.json')?{...e,raw:JSON.stringify({...info,edition})}:e);
    const {job,jobFile}=await fixture(t,zip(files));
    job.version='v0.3.0-minimal';job.edition='minimal';
    if(edition==='minimal') {
      await install(job,jobFile);
      assert.equal(await fs.readFile(job.executable,'utf8'),'new app');
    } else {
      await assert.rejects(install(job,jobFile),/类型不匹配/);
      assert.equal(await fs.readFile(job.executable,'utf8'),'old app');
    }
  }
});
test('malicious paths and symlinks cannot escape or redirect extraction',async t=>{
  for(const bad of ['../outside','/outside','C:/outside','a/../../outside','a\\..\\outside','a./outside'])assert.throws(()=>safeName(bad));
  for(const extra of [[{name:'../outside',raw:'bad'}],[{name:'UmekoCpp/link',raw:'../../outside',mode:0o120777}],
    [{name:'UmekoCpp/link',raw:'runtime',mode:0o120777},{name:'UmekoCpp/link/injected',raw:'bad'}]]) {
    const {job,jobFile,base}=await fixture(t,zip(entries(extra)));
    await assert.rejects(install(job,jobFile));
    assert.equal(await fs.readFile(job.executable,'utf8'),'old app');
    await assert.rejects(fs.stat(path.join(base,'outside')));
  }
});
test('wrong payload version and missing runtime are rejected before replacement',async t=>{
  for(const files of [entries().filter(e=>!e.name.includes('/runtime/node/')),entries().map(e=>e.name.endsWith('build-info.json')?{...e,raw:JSON.stringify({...info,version:'99.0.0'})}:e)]) {
    const {job,jobFile}=await fixture(t,zip(files));await assert.rejects(install(job,jobFile));
    assert.equal(await fs.readFile(job.executable,'utf8'),'old app');
  }
});
test('replacement failure rolls back the existing directory',async t=>{
  const {job,jobFile}=await fixture(t,zip(entries()));
  const destination=await fs.realpath(job.installDir);
  const rename=fs.rename;
  fs.rename=async(source,target)=>{if(source.includes('.umeko-stage-')&&target===destination)throw Error('injected replacement failure');return rename(source,target);};
  try {await assert.rejects(install(job,jobFile),/injected/);} finally {fs.rename=rename;}
  assert.equal(await fs.readFile(job.executable,'utf8'),'old app');
});
test('interactive install can retry a busy folder or close cleanly', {timeout:45000}, async t=>{
  for (const close of [false,true]) {
    const bytes=zip(entries()), {job,jobFile,base}=await fixture(t,bytes);
    const held=path.join(base,'held');
    await fs.writeFile(held,'');
    const destination=await fs.realpath(job.installDir);
    const preload=`
      import fs from 'node:fs';
      import fsp from 'node:fs/promises';
      const rename = fsp.rename;
      fsp.rename = (source, target) => {
        if (source === ${JSON.stringify(destination)} && fs.existsSync(${JSON.stringify(held)})) {
          throw Object.assign(Error('busy'), {code:'EBUSY'});
        }
        return rename(source, target);
      };
    `;
    const entry=fileURLToPath(new URL('../runtime/update-engine.mjs',import.meta.url));
    const child=spawn(process.execPath,['--import','data:text/javascript,'+encodeURIComponent(preload),
      entry,'install',jobFile,'--interactive'],{windowsHide:true,stdio:['pipe','pipe','inherit'],timeout:25000});
    const exited=once(child,'close');
    let attempts=0, terminal;
    try {
      for await (const line of createInterface({input:child.stdout})) {
        const status=JSON.parse(line);
        terminal=status.state;
        if (status.state !== 'blocked') continue;
        attempts++;
        assert.match(status.message,/安装目录正被/);
        assert.equal(await fs.readFile(job.executable,'utf8'),'old app');
        if (close) child.stdin.end();
        else {
          if (attempts === 2) await fs.unlink(held);
          child.stdin.write('retry\n');
        }
      }
      assert.equal((await exited)[0],close?1:0);
    } finally {
      if (child.exitCode===null && child.signalCode===null) child.kill();
      await exited;
    }
    assert.equal(attempts,close?1:2);
    assert.equal(terminal,close?'error':'complete');
    assert.equal(await fs.readFile(job.executable,'utf8'),close?'old app':'new app');
    assert.deepEqual(await fs.readFile(job.archive),bytes);
    assert.ok(!(await fs.readdir(base)).some(name=>name.endsWith('.update-lock') || name.startsWith('.umeko-stage-')));
  }
});

test('prepare copies the helper executable and runtime outside the install directory',async t=>{
  const {job,jobFile}=await fixture(t,zip(entries()));
  await fs.writeFile(path.join(job.installDir,'build-info.json'),JSON.stringify(info));
  await prepare(job,jobFile);
  const prepared=JSON.parse(await fs.readFile(jobFile,'utf8'));
  assert.ok(!prepared.helperExe.startsWith(job.installDir+path.sep));
  assert.equal(await fs.readFile(prepared.helperExe,'utf8'),'old app');
});

test('an uncommitted or cancelled handoff never replaces the application',async t=>{
  for(const cancelled of [false,true]) {
    const {job,jobFile}=await fixture(t,zip(entries()));
    if(cancelled)await fs.writeFile(jobFile+'.cancel','{}'); else await fs.rm(jobFile+'.commit');
    await assert.rejects(install(job,jobFile),/未修改现有版本/);
    assert.equal(await fs.readFile(job.executable,'utf8'),'old app');
  }
});
test('framework-style internal symlinks survive installation', {skip:process.platform==='win32'}, async t=>{
  for(const format of ['zip','tar']) {
    const extra=format==='zip'?[{name:'UmekoCpp/node-link',raw:'runtime/node',mode:0o120777}]:[{name:'UmekoCpp/node-link',target:'runtime/node'}];
    const {job,jobFile}=await fixture(t,format==='zip'?zip(entries(extra)):tar(entries(extra)),format==='zip'?'.zip':'.tar.gz');
    await install(job,jobFile);
    assert.equal(await fs.readlink(path.join(job.installDir,'node-link')),'runtime/node');
  }
});
test('existing installation paths through a directory alias are canonicalized', {skip:process.platform==='win32'}, async t=>{
  const {job,jobFile,base}=await fixture(t,zip(entries()));
  const alias=path.join(base,'installed-alias');
  await fs.symlink(job.installDir,alias);
  job.executable=path.join(alias,exe);
  await install(job,jobFile);
  assert.equal(await fs.readFile(job.executable,'utf8'),'new app');
});
