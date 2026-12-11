load("@prelude//cfg/exec_platform:marker.bzl", "get_exec_platform_marker")

def _remote_cache_platform_impl(ctx: AnalysisContext) -> list[Provider]:
  cfg = ConfigurationInfo(
    constraints = ctx.attrs.cpu[ConfigurationInfo].constraints | ctx.attrs.os[ConfigurationInfo].constraints,
    values = {},
  )
  platform = ExecutionPlatformInfo(
    label = ctx.label.raw_target(),
    configuration = cfg,
    executor_config = CommandExecutorConfig(
      local_enabled = True,
      remote_enabled = False,
      remote_cache_enabled = True,
      allow_cache_uploads = True,
      remote_execution_properties = {},
      remote_execution_use_case = "buck2-default",
    ),
  )
  return [
    DefaultInfo(),
    platform,
    PlatformInfo(label = str(ctx.label.raw_target()), configuration = cfg),
    ExecutionPlatformRegistrationInfo(
      platforms = [platform],
      exec_marker_constraint = get_exec_platform_marker(),
    ),
  ]

remote_cache_platform = rule(
  impl = _remote_cache_platform_impl,
  attrs = {
    "cpu": attrs.dep(providers = [ConfigurationInfo]),
    "os": attrs.dep(providers = [ConfigurationInfo]),
  },
)
