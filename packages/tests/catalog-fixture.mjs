// Regenerate both releases with scripts/generate_library_test_archives.dl.
import {readFile} from 'node:fs/promises';
import {readArchive, verifyPackage} from '../archive.mjs';

export async function catalogFixture(revision) {
  const archive = await readFile(new URL(`./fixtures/catalog-${revision}.zip`, import.meta.url));
  const {manifest} = await verifyPackage(await readArchive(archive));
  return {archive, contentHash: manifest.contentHash};
}
