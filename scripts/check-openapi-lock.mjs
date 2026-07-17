import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';


const contractBytes = readFileSync(new URL('../contracts/openapi.json', import.meta.url));
const lock = JSON.parse(readFileSync(
  new URL('../contracts/openapi.lock.json', import.meta.url),
  'utf8',
));

if (lock.format !== 'openocean.studio.openapi_lock.v1') {
  throw new Error(`unsupported OpenAPI lock format: ${lock.format}`);
}
if (lock.rest_contract !== 'openocean.service.rest.v1') {
  throw new Error(`unsupported REST contract: ${lock.rest_contract}`);
}
const digest = createHash('sha256').update(contractBytes).digest('hex');
if (digest !== lock.openapi_sha256) {
  throw new Error(`OpenAPI digest mismatch: expected ${lock.openapi_sha256}, got ${digest}`);
}
