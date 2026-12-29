import { readFileSync, writeFileSync } from 'node:fs';

const files = process.argv.slice(2);
for (const file of files) {
	const text = readFileSync(file, 'utf8').replace(/^\uFEFF/, '').replace(/\r?\n/g, '\r\n');
	writeFileSync(file, text);
}
