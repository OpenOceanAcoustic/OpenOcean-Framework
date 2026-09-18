
export async function ensureOk(response: Response, prefix: string): Promise<void> {
  if (response.ok) return;
  let message = `${prefix}: ${response.status}`;
  try {
    const payload = (await response.json()) as { status?: { message?: string }; detail?: string };
    message = payload.status?.message ?? payload.detail ?? message;
  } catch {
    const text = await response.text().catch(() => '');
    if (text) message = `${message} ${text.slice(0, 240)}`;
  }
  throw new Error(message);
}
