import {createRequire} from 'module'; const {chromium}=createRequire(process.argv[2]+'/x.js')('playwright');
const br=await chromium.launch({channel:'chrome',headless:true}); 
await Promise.all(['opengl','webgpu'].map(async b=>{const p=await br.newPage({viewport:{width:640,height:480}});const L=s=>console.log('chrome/'+b,s.slice(0,900));let done;const d=new Promise(r=>done=r);
p.on('console',m=>{L(m.text());if(m.text().includes('DONE'))done()});p.on('pageerror',e=>L('PAGEERR '+e.message));
await p.goto('http://127.0.0.1:'+process.argv[4]+'/page.html?e=chrome'+'&m=4'+'&b='+b);await Promise.race([d,new Promise(r=>setTimeout(r,25000))]);await p.screenshot({path:process.argv[3]+'/shot-'+b+'-chrome.png'})}));await br.close();
