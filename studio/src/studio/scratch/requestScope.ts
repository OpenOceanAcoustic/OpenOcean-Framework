/** A late response can only commit into the view that requested it. */
export class RequestScope {
  private revision = 0;
  capture(): () => boolean {
    const revision = this.revision;
    return () => revision === this.revision;
  }
  invalidate(): void { this.revision += 1; }
  next(): () => boolean {
    this.invalidate();
    return this.capture();
  }
}
