export const STUDIO_VERSION = __OPENOCEAN_STUDIO_VERSION__;
export let PRODUCT_VERSION = STUDIO_VERSION;

export function setProductVersion(version: string): void {
  PRODUCT_VERSION = version || STUDIO_VERSION;
}
