// Deterministic state regressions using the actual player module and offline media event fixtures.
import vm from 'node:vm'
import {readFile} from 'node:fs/promises'
import assert from 'node:assert/strict'

async function createPlayer() {
  let now=100, sequence=0
  const timers=new Map(),nodes=new Map()
  class Node extends EventTarget {
    constructor(){super();this.hidden=false;this.dataset={};this.textContent='';this.value='80';this.attributes={}}
    setAttribute(k,v){this.attributes[k]=v}
    removeAttribute(k){delete this.attributes[k];if(k==='src')this.src=''}
    replaceChildren(...children){this.children=children;this.value=children[0]?.value??''}
    closest(){return nodes.get('.screen')}
  }
  class Media extends Node {
    constructor(){super();this.paused=true;this.seeking=false;this.ended=false;this.readyState=4;this.duration=100;this.videoWidth=1920;this.videoHeight=1080;this.volume=1;this.muted=false;this.playbackRate=1;this._time=0}
    get currentTime(){return this._time}
    set currentTime(value){this._time=value;this.seeking=true;this.dispatchEvent(new Event('seeking'));queueMicrotask(()=>{this.seeking=false;this.dispatchEvent(new Event('seeked'))})}
    pause(){if(!this.paused){this.paused=true;queueMicrotask(()=>this.dispatchEvent(new Event('pause')))}}
    play(){this.paused=false;queueMicrotask(()=>this.dispatchEvent(new Event('play')));return Promise.resolve()}
    load(){this.pause();this.ended=false;this.error=null;this._time=0;this.readyState=4;queueMicrotask(()=>this.dispatchEvent(new Event('loadedmetadata')))}
  }
  for(const id of ['#title','#status','#quality','#resolution','#player-loading','#loading-text','#loading-hint','#player','#player-cover','#fullscreen-video','.screen'])nodes.set(id,new Node())
  for(const id of ['#video','#audio'])nodes.set(id,new Media())
  const window=new EventTarget(),document=new EventTarget()
  document.querySelector=id=>nodes.get(id)
  document.createElement=()=>new Node()
  const setTimer=(fn,delay,interval=false)=>{const id=++sequence;timers.set(id,{fn,at:now+delay,interval:interval?delay:0});return id}
  const sandbox={window,document,location:{href:'https://yaozhu-player.invalid/',origin:'https://yaozhu-player.invalid'},URL,Event,performance:{now:()=>now},queueMicrotask,setTimeout:(fn,delay)=>setTimer(fn,delay),clearTimeout:id=>timers.delete(id),setInterval:(fn,delay)=>setTimer(fn,delay,true),clearInterval:id=>timers.delete(id)}
  vm.runInNewContext(await readFile(process.argv[2] || new URL('../playback-prototype/player.js', import.meta.url),'utf8'),sandbox)
  const player=window.yaozhuPlayer
  await player.load({title:'offline fixture',video:[{quality:80,url:'https://yaozhu-player.invalid/media/1/80'}],audio:{url:'https://yaozhu-player.invalid/media/1/audio'}},80,0,true)
  for(let i=0;i<10;i++)await Promise.resolve()
  return {player,video:nodes.get('#video'),audio:nodes.get('#audio'),window,nodes}
}

let failed=0
for(const [name,check] of [
  ['queued ended from an old source must not pause a playing new source',async ({player,video})=>{assert.equal(player.snapshot().wanted,true);video.dispatchEvent(new Event('ended'));await Promise.resolve();assert.equal(player.snapshot().wanted,true);assert.equal(player.snapshot().videoPaused,false)}],
  ['explicit pause during buffering must dismiss the loading overlay',async ({player,video})=>{video.readyState=2;video.dispatchEvent(new Event('waiting'));assert.equal(player.snapshot().loading,true);player.pause();assert.equal(player.snapshot().loading,false);assert.equal(player.snapshot().buffering,false)}],
  ['real end stops both tracks and shows completion',async ({player,video})=>{video.ended=true;video.dispatchEvent(new Event('ended'));assert.equal(player.snapshot().wanted,false);assert.equal(player.snapshot().audioPaused,true);assert.equal(player.snapshot().status,'播放结束')}],
  ['queued pause after a resumed play does not cancel playback',async ({player,video})=>{video.pause();await video.play();for(let i=0;i<5;i++)await Promise.resolve();assert.equal(player.snapshot().wanted,true);assert.equal(player.snapshot().audioPaused,false)}],
  ['stop resets tracks, ready status and loading state',async ({player,video})=>{video.readyState=2;video.dispatchEvent(new Event('waiting'));player.stop();assert.equal(player.snapshot().phase,'idle');assert.equal(player.snapshot().loading,false);assert.equal(player.snapshot().videoPaused,true);assert.equal(player.snapshot().audioPaused,true)}],
]){
 try{await check(await createPlayer());console.log(`PASS: ${name}`)}catch(error){failed++;console.log(`FAIL: ${name}: ${error.message.split('\n')[0]}`)}
}
if(failed)process.exitCode=1
