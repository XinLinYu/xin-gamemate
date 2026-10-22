// Explicit test data for the real CEF host; never used by the application.
import { randomUUID } from 'node:crypto';
import { access, copyFile, mkdir, writeFile } from 'node:fs/promises';
import { DatabaseSync } from 'node:sqlite';
import path from 'node:path';

const [profileArg, targetArg, steamRoot] = process.argv.slice(2);
if (!profileArg || !targetArg) throw new Error('Usage: node tests/prepare-ui-fixture.mjs <new-profile> <signed-no-argument-target> [steam-root]');
const profile = path.resolve(profileArg);
const databasePath = path.join(profile, 'library.sqlite3');
if (await access(databasePath).then(() => true, () => false)) throw new Error('Refusing to overwrite an existing profile');
await mkdir(path.join(profile, 'covers'), { recursive: true });
const target = path.resolve(targetArg);
await access(target);
const games = [
  { name: '本机启动验证', source: 'manual', launch: target },
  { name: '黑神话：悟空', app: '2358720' },
  { name: '艾尔登法环', app: '1245620' },
  { name: '赛博朋克 2077', app: '1091500' },
  { name: '博德之门 3', app: '1086940' },
  { name: '空洞骑士', app: '367520' },
  { name: '星露谷物语', app: '413150' },
  { name: '失效入口验证', source: 'manual', launch: path.join(profile, 'missing.exe') },
];
const database = new DatabaseSync(databasePath);
try {
  database.exec("CREATE TABLE games(id TEXT PRIMARY KEY,name TEXT NOT NULL,source TEXT NOT NULL,launch TEXT NOT NULL,identity TEXT NOT NULL UNIQUE,cover TEXT NOT NULL DEFAULT ''); CREATE TABLE preferences(key TEXT PRIMARY KEY,value TEXT NOT NULL);");
  const insert = database.prepare('INSERT INTO games(id,name,source,launch,identity,cover) VALUES(?,?,?,?,?,?)');
  for (const game of games) {
    game.id = randomUUID();
    let cover = '';
    if (steamRoot && game.app) {
      const cached = path.join(steamRoot, 'appcache', 'librarycache', game.app, 'library_600x900.jpg');
      if (await access(cached).then(() => true, () => false)) {
        cover = game.id + '.jpg';
        await copyFile(cached, path.join(profile, 'covers', cover));
      }
    }
    insert.run(game.id, game.name, game.source ?? 'steam', game.launch ?? 'steam://run/' + game.app, 'fixture:' + game.id, cover);
  }
} finally { database.close(); }
const fixture = { purpose: 'Explicit UI fixtures, not the user game library', probeId: games[0].id, missingId: games.at(-1).id };
await writeFile(path.join(profile, 'fixture.json'), JSON.stringify(fixture, null, 2));
console.log('Prepared ' + games.length + ' explicit fixture games in an isolated profile.');
