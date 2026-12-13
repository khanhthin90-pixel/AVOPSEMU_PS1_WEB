// Usage: node smoke.mjs <dir with avopsemu.js + avopsemu.wasm>
import fs from 'node:fs'; import path from 'node:path'; import {pathToFileURL} from 'node:url'; import crypto from 'node:crypto';
const dir=path.resolve(process.argv[2]);
const wasm=fs.readFileSync(path.join(dir,'avopsemu.wasm'));
for(const f of ['avopsemu.js','avopsemu.wasm'])console.log(f,crypto.createHash('sha256').update(fs.readFileSync(path.join(dir,f))).digest('hex'));
console.log('WebAssembly.validate',WebAssembly.validate(wasm));
// .js is built as an ES module; import it through an .mjs copy without altering bytes
fs.copyFileSync(path.join(dir,'avopsemu.js'),'glue.mjs');
globalThis.window=globalThis;
const {spawn}=await import('node:child_process');
const port=8100+Math.floor(Math.random()*800);
const srv=spawn('python3',['-m','http.server',String(port),'--bind','127.0.0.1','--directory',dir],{stdio:'ignore'});process.on('exit',()=>srv.kill());
await new Promise(r=>setTimeout(r,1000));
const create=(await import(pathToFileURL(path.resolve('glue.mjs')).href+'?'+Date.now())).default;
const M=await create({locateFile:f=>`http://127.0.0.1:${port}/${f}`,printErr:s=>console.log('[stderr]',s)});
const fail=m=>{console.log('FAIL:',m);process.exit(1)};
const ok=(c,m)=>{if(!c)fail(m);console.log('ok  ',m)};
const str=p=>{let e=p;while(M.HEAPU8[e])e++;return Buffer.from(M.HEAPU8.slice(p,e)).toString()};
const boot=M.cwrap('avw_boot','number',['string','string']);
// Missing BIOS must raise a C++ exception that is caught (exceptions still work)
ok(boot('/nope.bin','')===1 && str(M._avw_error()).length>0,'missing BIOS -> caught C++ exception: '+str(M._avw_error()));
// Synthetic 512 KiB BIOS: store a counter to RAM forever
const bios=new Uint8Array(524288), dv=new DataView(bios.buffer);
[0x3c088000,0x35081000,0x24090000,0x25290001,0xad090000,0x1000fffd,0x00000000].forEach((w,i)=>dv.setUint32(i*4,w>>>0,true));
M.FS.writeFile('/bios.bin',bios);
ok(boot('/bios.bin','')===0,'boot synthetic BIOS '+str(M._avw_error()));
let total=0,frames=0,video=0;
for(let i=0;i<120;i++){total+=M._avw_run(33868800/60,1000);if(!M._avw_is_running())fail('stopped: '+str(M._avw_error()));
 frames+=M._avw_audio_pull();video+=M._avw_video_update(0);}
ok(total>=2*33868800*0.99,'clocks '+total);
ok(M._avw_instructions()>1e6,'instructions '+M._avw_instructions());
ok(M._avw_vblanks()>=110,'vblanks '+M._avw_vblanks()+', video updates '+video);
ok(frames===M._avw_spu_generated()&&frames>80000,'SPU frames '+frames+' dropped '+M._avw_spu_dropped());
M._avw_video_update(1);const w=M._avw_video_width(),h=M._avw_video_height(),p=M._avw_video_data();
ok(w>0&&h>0&&M.HEAPU8[p+3]===255,`framebuffer ${w}x${h}`);
const pc=M._avw_pc()>>>0; ok(pc>=0xbfc0000c&&pc<=0xbfc0001c,'PC in test loop 0x'+pc.toString(16));
M._avw_set_pad(0xbfff); ok(M._avw_reset()===0&&M._avw_is_running()===1,'pad publish + reset');
console.log('SMOKE PASS',dir);process.exit(0);
