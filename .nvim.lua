local root = vim.fs.root(vim.fn.getcwd(), ".buckroot")
if not root then
  return
end

local TIMEOUT_MS = 5000
local RESOLVE = { "buck2", "run", "--emit-shell", "toolchains//:llvm[clang-format]" }

local function run(cmd, opts)
  return vim.system(cmd, vim.tbl_extend("force", { cwd = root, text = true }, opts or {}))
    :wait(TIMEOUT_MS)
end

local function skip(reason)
  vim.notify("format on save skipped: " .. reason, vim.log.levels.WARN)
end

local function format(buf)
  local resolved = run(RESOLVE)
  if resolved.code ~= 0 then
    skip(("`%s` exited %d"):format(table.concat(RESOLVE, " "), resolved.code))
    return
  end

  local lines = vim.api.nvim_buf_get_lines(buf, 0, -1, false)
  local result = run({
    "sh", "-c", 'eval "$0 \\"\\$@\\""',
    vim.trim(resolved.stdout),
    "--assume-filename=" .. vim.api.nvim_buf_get_name(buf),
  }, { stdin = table.concat(lines, "\n") .. "\n" })
  if result.code ~= 0 then
    skip(("clang-format exited %d: %s"):format(result.code, vim.trim(result.stderr)))
    return
  end

  local formatted = vim.split(result.stdout, "\n", { plain = true })
  table.remove(formatted)
  if vim.deep_equal(formatted, lines) then
    return
  end
  local view = vim.fn.winsaveview()
  vim.api.nvim_buf_set_lines(buf, 0, -1, false, formatted)
  vim.fn.winrestview(view)
end

vim.api.nvim_create_autocmd("BufWritePre", {
  group = vim.api.nvim_create_augroup("sqlite_pack_format", {}),
  pattern = { "*.c", "*.cc", "*.cpp", "*.h", "*.hpp" },
  callback = function(args)
    if not vim.fs.relpath(root, vim.api.nvim_buf_get_name(args.buf)) then
      return
    end
    format(args.buf)
  end,
})
