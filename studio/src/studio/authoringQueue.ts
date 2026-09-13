export class AuthoringQueue {
  private tail: Promise<void> = Promise.resolve();

  constructor(private readonly isCurrent: () => boolean = () => true) {}

  run<T>(operation: () => Promise<T>): Promise<T> {
    const execute = () => {
      if (!this.isCurrent()) throw new Error('authoring session changed; queued edit was not submitted');
      return operation();
    };
    const result = this.tail.then(execute, execute);
    this.tail = result.then(() => undefined, () => undefined);
    return result;
  }
}
