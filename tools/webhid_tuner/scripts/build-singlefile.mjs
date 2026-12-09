import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import * as esbuild from 'esbuild';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const rootDir = path.resolve(__dirname, '..');
const distDir = path.join(rootDir, 'dist');
const publicDir = path.join(rootDir, 'public');

const pkg = JSON.parse(fs.readFileSync(path.join(rootDir, 'package.json'), 'utf-8'));

fs.rmSync(distDir, { recursive: true, force: true });
fs.mkdirSync(distDir, { recursive: true });

const isDebugSuite = process.env.VITE_DEBUG_SUITE === '1';

if (fs.existsSync(publicDir)) {
  for (const name of fs.readdirSync(publicDir)) {
    const srcPath = path.join(publicDir, name);
    const dstPath = path.join(distDir, name);
    if (name === 'sw.js') {
      const swRaw = fs.readFileSync(srcPath, 'utf-8');
      const swStamped = swRaw.replace(
        /const\s+CACHE_NAME\s*=\s*['"][^'"]+['"]/,
        `const CACHE_NAME = 'ascendance-webhid-tuner-v${pkg.version}${isDebugSuite ? '-debug' : ''}'`
      );
      fs.writeFileSync(dstPath, swStamped, 'utf-8');
    } else {
      fs.copyFileSync(srcPath, dstPath);
    }
  }
}

const result = await esbuild.build({
  entryPoints: [path.join(rootDir, 'src/main.jsx')],
  bundle: true,
  minify: true,
  write: false,
  format: 'iife',
  target: ['es2020'],
  jsx: 'automatic',
  define: {
    'process.env.NODE_ENV': '"production"',
    __ASCENDANCE_DEBUG_SUITE__: isDebugSuite ? 'true' : 'false',
  },
  outdir: distDir,
});

let jsCode = '';
let cssCode = '';
for (const file of result.outputFiles) {
  if (file.path.endsWith('.js')) jsCode += file.text;
  else if (file.path.endsWith('.css')) cssCode += file.text;
}

const template = fs.readFileSync(path.join(rootDir, 'index.html'), 'utf-8');
const withoutDevScript = template.replace(
  /<script\s+type="module"\s+src="\/src\/main\.jsx"><\/script>/i,
  ''
);

const safeJs = jsCode.replace(/<\/script>/gi, '<\\/script>');
const bundledHtml = withoutDevScript
  .replace('</head>', () => `    <style>${cssCode}</style>\n</head>`)
  .replace('</body>', () => `    <script>${safeJs}</script>\n</body>`);

fs.writeFileSync(path.join(distDir, 'index.html'), bundledHtml, 'utf-8');
console.log(
  `Built single-file WebHID ${isDebugSuite ? 'DEBUG ' : ''}tuner -> dist/index.html (${(Buffer.byteLength(bundledHtml) / 1024).toFixed(1)} KB)`
);
