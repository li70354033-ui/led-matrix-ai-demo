// The same CSG solids used for the printer files. All code and geometry are local.
(() => {
const el=id=>document.getElementById(id),canvas=el('assembly'),gl=canvas.getContext('webgl',{antialias:true,alpha:true,preserveDrawingBuffer:true});
if (!gl){el('viewer').hidden=true;el('flat').hidden=false;return;}
function shader(type,source) {
  const s=gl.createShader(type);gl.shaderSource(s,source);gl.compileShader(s);
  if (!gl.getShaderParameter(s,gl.COMPILE_STATUS))throw Error(gl.getShaderInfoLog(s));return s;
}
const program=gl.createProgram();
gl.attachShader(program,shader(gl.VERTEX_SHADER,
'attribute vec3 a,n,c; attribute float e; uniform vec3 angles; uniform float endView; uniform vec2 scale; varying vec3 tint;'+
'vec3 orient(vec3 p){float cy=cos(angles.x), sy=sin(angles.x),cp=cos(angles.y),sp=sin(angles.y);'+
'vec3 v=vec3(cy*p.x-sy*p.z,p.y,sy*p.x+cy*p.z);return vec3(v.x,cp*v.y-sp*v.z,sp*v.y+cp*v.z);}'+
'void main(){vec3 v=orient(a-vec3(0.,0.,e*angles.z));vec2 xy=endView>0.5 ? vec2(v.y,-v.x) : v.xy;gl_Position=vec4(xy*scale,-v.z/250.,1.);'+
'vec3 N=orient(n);if(endView>0.5)N=vec3(N.y,-N.x,N.z);float L=0.64+0.39*max(0.,dot(N,normalize(vec3(-0.42,0.76,0.69))));'+
'tint=c*L;}'));
gl.attachShader(program,shader(gl.FRAGMENT_SHADER,
'precision mediump float;varying vec3 tint;uniform float alpha;void main(){gl_FragColor=vec4(tint,alpha);}'));
gl.linkProgram(program);gl.useProgram(program);
const u=k=>gl.getUniformLocation(program,k);
const tris=[];
function add(name,color,e,alpha,verts,faces){
 const rgb=[1,3,5].map(i=>parseInt(color.slice(i,i+2),16)/255);
 for(const [ia,ib,ic] of faces){
  const A=verts[ia],B=verts[ib],C=verts[ic],v=B.map((x,i)=>x-A[i]),w=C.map((x,i)=>x-A[i]);
  const n=[w[1]*v[2]-w[2]*v[1],w[2]*v[0]-w[0]*v[2],w[0]*v[1]-w[1]*v[0]];
  const len=Math.hypot(...n)||1,N=n.map(x=>-x/len);
  for(const p of [A,B,C]) tris.push(...p,...N,...rgb,e);
 }
}
const glass=assemblyData.find(a=>a[0]==='glass');
for(const part of assemblyData) if(part!==glass)add(...part);

for(let i=0;i<768;i++){
 const col=i%48,row=Math.floor(i/48),x=col*2-47,y=15-row;
 const on=(col===16&&row>=3&&row<=12)||((row===3||row===12)&&col>=17&&col<=21)||
          ((row===4||row===11)&&col===22)||(col===23&&row>=5&&row<=10)||
          (col===29&&row>=3&&row<=12)||(col===28&&row===4)||(col===27&&row===5)||
          (row===12&&col>=26&&col<=32);
 const w=on?.74:.45,h=on?.69:.27;
 add('led',on?'#ff632f':'#343c3b',.4,1,[[x-w,y-h,7.6],[x+w,y-h,7.6],[x+w,y+h,7.6],[x-w,y+h,7.6]],[[0,1,2],[0,2,3]]);
}
const opaque=tris.length/10;
add(...glass);
const vb=gl.createBuffer();gl.bindBuffer(gl.ARRAY_BUFFER,vb);gl.bufferData(gl.ARRAY_BUFFER,new Float32Array(tris),gl.STATIC_DRAW);
for(const [field,start] of [['a',0],['n',3],['c',6],['e',9]]){
 const idx=gl.getAttribLocation(program,field);gl.enableVertexAttribArray(idx);
 gl.vertexAttribPointer(idx,field==='e'?1:3,gl.FLOAT,false,40,start*4);
}
gl.enable(gl.DEPTH_TEST);
let endView=0;let yaw=.54,pitch=.30,exp=0,zoom=1,pointer;
function draw(){
 const dpr=Math.min(window.devicePixelRatio||1,2.25);
 const w=canvas.width=Math.max(1,Math.round(canvas.clientWidth*dpr)),h=canvas.height=Math.max(1,Math.round(canvas.clientHeight*dpr));
 gl.viewport(0,0,w,h);
 const estimatedX=77*Math.abs(Math.cos(yaw))+(15+exp*2.8)*Math.abs(Math.sin(yaw));
 const estimatedY=29*Math.abs(Math.cos(pitch))+Math.abs(Math.sin(pitch))*(77*Math.abs(Math.sin(yaw))+(15+exp*2.8)*Math.abs(Math.cos(yaw)));
 gl.uniform1f(u('endView'),endView);
 const s=zoom*.92*Math.min(w/(2*(endView?estimatedY:estimatedX)),h/(2*(endView?estimatedX:estimatedY)));
 gl.clearColor(0,0,0,0);gl.clear(gl.COLOR_BUFFER_BIT|gl.DEPTH_BUFFER_BIT);
 gl.uniform3f(u('angles'),yaw,pitch,exp);gl.uniform2f(u('scale'),2*s/w,2*s/h);
 gl.uniform1f(u('alpha'),1);gl.drawArrays(gl.TRIANGLES,0,opaque);
 gl.enable(gl.BLEND);gl.blendFunc(gl.SRC_ALPHA,gl.ONE_MINUS_SRC_ALPHA);
 gl.frontFace(gl.CCW);gl.enable(gl.CULL_FACE);gl.cullFace(gl.BACK);
 gl.uniform1f(u('alpha'),.30);gl.drawArrays(gl.TRIANGLES,opaque,tris.length/10-opaque);
 gl.disable(gl.CULL_FACE);gl.disable(gl.BLEND);
}
function show(v){
 [yaw,pitch,exp]=v;endView=+(v===views.side);zoom=1;
 for (const b of document.querySelectorAll('[data-view]')) b.classList.toggle('on',views[b.dataset.view]===v);el('apart').value=exp;draw();
}
const views={normal:[.54,.3,0],side:[Math.PI/2,0,0],open:[.91,.32,19],rear:[Math.PI-.48,.18,0]};
for(const b of document.querySelectorAll('[data-view]'))b.onclick=()=>show(views[b.dataset.view]);
el('apart').oninput=ev=>{exp=Number(ev.target.value);draw();};
canvas.onpointerdown=ev=>{canvas.setPointerCapture(ev.pointerId);pointer=ev;};
canvas.onpointermove=ev=>{
 if(!pointer||pointer.pointerId!==ev.pointerId)return;
 let dx=ev.clientX-pointer.clientX,dy=ev.clientY-pointer.clientY;if(endView)[dx,dy]=[dy,-dx];yaw-=(dx)*.012;pitch=Math.max(-1.52,Math.min(1.52,pitch+dy*.009));pointer=ev;draw();
};
canvas.onpointerup=canvas.onpointercancel=()=>pointer=null;
canvas.addEventListener('wheel',ev=>{if(!ev.ctrlKey)return;ev.preventDefault();zoom=Math.min(3,Math.max(.5,zoom*Math.exp(-ev.deltaY*.002)));draw();},{passive:false});
new ResizeObserver(draw).observe(canvas);draw();
})();
