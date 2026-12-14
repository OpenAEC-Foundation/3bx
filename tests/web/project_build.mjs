// Build source snapshots from another working directory through both frontends.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import {execFileSync, spawnSync} from 'node:child_process';
const root=path.resolve(import.meta.dirname,'../..');
const native=path.resolve(process.argv[2]??'build/dynlex');
const directory=await fs.mkdtemp(path.join(os.tmpdir(),'dynlex-project-build-'));
async function checkBrowserWorker() {
  const bundle=path.join(directory,'worker');
  await fs.mkdir(bundle);
  await fs.writeFile(path.join(bundle,'package.json'),'{"type":"module"}');
  const runtime=path.join(root,'src/web/ide/public/compiler');
  for(const name of await fs.readdir(runtime)) {
    if(name.startsWith('runtime') && name.endsWith('.js'))
      await fs.copyFile(path.join(runtime,name),path.join(bundle,name));
  }
  for(const name of ['run-worker.js','program-results.js'])
    await fs.copyFile(path.join(root,'src/web/compiler',name),path.join(bundle,name));
  const harness=path.join(bundle,'invoke.mjs');
  await fs.writeFile(harness,`
    import {readFile} from 'node:fs/promises';
    const messages=[];
    globalThis.self={postMessage: message => messages.push(message)};
    await import('./run-worker.js');
    const wasm=await readFile(process.argv[2]);
    const files={'/nested/input.txt':new TextEncoder().encode('worker input')};
    await self.onmessage({data:{id:1,payload:{wasm,files,resultFiles:Object.keys(files),outputLimit:1024}}});
    console.log(JSON.stringify(messages));
  `);
  const invoke=name=>spawnSync(process.execPath,[harness,path.join(directory,name+'.wasm')],{cwd:bundle,encoding:'utf8',timeout:5000});
  const successful=invoke('program');
  assert.ifError(successful.error);
  assert.equal(successful.status,0,successful.stderr);
  const messages=JSON.parse(successful.stdout);
  assert.deepEqual(messages.at(-1).result.files,{'/nested/input.txt':'worker input'});
  assert.equal(messages.filter(message=>message.event?.type==='program-output').map(message=>message.event.output).join(''),'42\n63\n');
  const failed=invoke('exit');
  assert.ifError(failed.error);
  assert.equal(failed.status,0,failed.stderr);
  assert.equal(JSON.parse(failed.stdout).at(-1).error,'An error occurred. Check the log.');
  assert.match(failed.stderr,/Program exited with status 17/);
}

try {
  const request=path.join(directory,'project.json');
  await fs.writeFile(request,JSON.stringify({sources:{
    'project/main.dl':'import lib/std.dl\nimport helpers.dl\nprint line doubled 21\nrun nested/child.dl\n',
    'project/helpers.dl':'doubled value means: @intrinsic("multiply", value, 2)\n',
    'project/nested/child.dl':'import lib/std.dl\nimport helpers.dl\nprint line child value\n',
    'project/nested/helpers.dl':'child value means: 63\n',
    'project/exit.dl':'import lib/std.dl\nrun nested/exit.dl\nprint line "unreachable"\n',
    'project/nested/exit.dl':'@intrinsic("return", 17)\n'
  },jobs:[{entry:'project/exit.dl',kind:'wasm',output:'exit.wasm'},
    {entry:'project/main.dl',kind:'wasm',output:'program.wasm'},
    {entry:'project/main.dl',kind:'wasm',traced:true,output:'traced.wasm'}]}));
  for(const frontend of ['browser','native']) {
    const env={...process.env};delete env.DYNLEX_PROJECT_COMPILER;
    if(frontend==='native') env.DYNLEX_PROJECT_COMPILER=native;
    execFileSync(process.execPath,[path.join(root,'scripts/compile_project.mjs'),request,directory],{cwd:directory,env,stdio:'inherit'});
    const childExit=spawnSync(process.execPath,[path.join(root,'scripts/run_program.mjs'),path.join(directory,'exit.wasm')],{cwd:directory,encoding:'utf8'});
    assert.equal(childExit.status,17,childExit.stderr);
    assert.equal(childExit.stdout,'');
    assert.equal(childExit.stderr,'');
    if(frontend==='browser') await checkBrowserWorker();
    for(const file of ['program','traced']) {
      const wasm=path.join(directory,file+'.wasm');
      assert(WebAssembly.validate(await fs.readFile(wasm)));
      const output=execFileSync(process.execPath,[path.join(root,'scripts/run_program.mjs'),wasm],{cwd:directory,encoding:'utf8'});
      if(file==='program') assert.equal(output,'42\n63\n');
      else {assert(output.includes('DYNLEX|TRACE|'));assert(output.includes('42\n'));assert(output.includes('63\n'));}
    }
  }
} finally {await fs.rm(directory,{recursive:true,force:true});}
console.log('Relocated project build: both frontends, standard library, nested imports, embedded programs and tracing passed.');
