const button = document.querySelector('button');
const hex = n => '#' + n.toString(16).padStart(6, '0');

function canvas() {
  const surface = document.createElement('canvas');
  surface.width = surface.height = 4;
  return surface;
}
function paint2d(surface) {
  const context = surface.getContext('2d');
  context.fillStyle = 'red';
  context.fillRect(0, 0, 4, 4);
  context.globalCompositeOperation = 'screen';
  context.fillStyle = 'blue';
  context.fillRect(0, 0, 4, 4);
  return String(context.getImageData(1, 1, 1, 1).data) === '255,0,255,255';
}
function fingerprint(gl) {
  const limits = [gl.MAX_TEXTURE_SIZE, gl.MAX_TEXTURE_IMAGE_UNITS, gl.MAX_VERTEX_ATTRIBS];
  const description = gl.getSupportedExtensions().sort().join(',') + ':' +
    limits.map(limit => gl.getParameter(limit)).join(',');
  let hash = 2166136261;
  for (const char of description) hash = Math.imul(hash ^ char.charCodeAt(0), 16777619);
  return hash & 0xffffff;
}
function paintGL(version) {
  const gl = canvas().getContext(version);
  if (!gl) return false;
  const modern = version === 'webgl2';
  const program = gl.createProgram();
  function attach(type, source) {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, (modern ? '#version 300 es\n' : '') + source);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(shader));
    gl.attachShader(program, shader);
    gl.deleteShader(shader);
  }
  attach(gl.VERTEX_SHADER, (modern ? 'in' : 'attribute') +
    ' vec2 point; void main(){gl_Position=vec4(point,0.,1.);}');
  attach(gl.FRAGMENT_SHADER, 'precision mediump float;' + (modern ? 'out vec4 color;' : '') +
    'void main(){' + (modern ? 'color' : 'gl_FragColor') + '=vec4(0.,1.,0.,1.);}');
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) return false;
  gl.useProgram(program);
  const buffer = gl.createBuffer();
  gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
  const position = gl.getAttribLocation(program, 'point');
  gl.enableVertexAttribArray(position);
  gl.vertexAttribPointer(position, 2, gl.FLOAT, false, 0, 0);
  gl.drawArrays(gl.TRIANGLES, 0, 3);
  const pixel = new Uint8Array(4);
  gl.readPixels(1, 1, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
  document.querySelector(modern ? '#ext2' : '#ext1').style.background = hex(fingerprint(gl));
  gl.deleteBuffer(buffer);
  gl.deleteProgram(program);
  return String(pixel) === '0,255,0,255' && gl.getError() === gl.NO_ERROR;
}
async function paintBitmap() {
  const surface = canvas();
  if (!paint2d(surface)) return false;
  const bitmap = await createImageBitmap(surface);
  const context = canvas().getContext('2d');
  context.drawImage(bitmap, 0, 0);
  bitmap.close();
  return String(context.getImageData(0, 0, 1, 1).data) === '255,0,255,255';
}
async function run() {
  const tests = [
    () => paint2d(canvas()), () => paint2d(new OffscreenCanvas(4, 4)),
    () => paintGL('webgl'), () => paintGL('webgl2'), paintBitmap,
    () => CSS.supports('mix-blend-mode', 'screen') && CSS.supports('filter', 'blur(2px)'),
    () => Math.abs(new DOMMatrix().rotate(0, 0, 90).b - 1) < 1e-8,
    () => new Promise(resolve => requestAnimationFrame(() => resolve(true))),
  ];
  let passed = 0;
  for (const [index, test] of tests.entries()) {
    try { if (await test()) passed |= 1 << index; } catch { /* 由主機回報缺少的能力。 */ }
  }
  button.onclick = () => { button.style.background = '#174ca2'; };
  button.style.background = hex(0xae0000 | passed);
}
run();
