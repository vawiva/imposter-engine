// Node resolve hook: lets Node run packages/core's TypeScript sources, whose relative imports omit ".ts".
export async function resolve(specifier, context, next) {
  if ((specifier.startsWith('./') || specifier.startsWith('../')) && !/\.[cm]?[jt]s$/.test(specifier)) {
    try { return await next(specifier + '.ts', context); } catch { /* fall through */ }
  }
  return next(specifier, context);
}
