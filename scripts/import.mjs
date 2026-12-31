import fs from 'node:fs';
import path from 'node:path';
import { execFileSync } from 'node:child_process';

const root = path.resolve(import.meta.dirname, '..');
const cwd = path.join(root, 'worktree');
const manifest = Bun.TOML.parse(fs.readFileSync(path.join(root, 'patches.toml'), 'utf8'));
const head = execFileSync('git', ['rev-parse', 'HEAD'], { cwd, encoding: 'utf8' }).trim();
if (head !== manifest.upstream) {
	throw new Error('start with an empty stack on the upstream commit in patches.toml');
}
for (const [entry, { author, date, message }] of Object.entries(manifest.patches)) {
	const match = /^entiny\/([A-Za-z0-9_-]+)\.patch$/.exec(entry);
	const split = author.lastIndexOf(' ');
	if (!match || split < 1 || !message) {
		throw new Error(`invalid metadata for ${entry}`);
	}
	const diff = fs.readFileSync(path.join(root, 'patches', entry));
	execFileSync('stg', [
		'import', '--name', `entiny__${match[1]}`,
		'--authname', author.slice(0, split), '--authemail', author.slice(split + 1),
		'--authdate', date,
	], {
		cwd,
		input: Buffer.concat([Buffer.from(`${message}\n\n---\n`), diff]),
		stdio: ['pipe', 'inherit', 'inherit'],
	});
}
