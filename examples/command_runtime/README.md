# Command Runtime Example

This folder records the M08 external command node shape.

The runtime contract is:

- Blueprint node id: `Command.External`
- Plugin id: `openocean.command`
- Data schema: `CommandJson`
- Pin type: `command.json`
- Input pin: `input`
- Output pin: `output`
- Cache identity: `Node.adapter_id` must match `CommandSpec.cache_identity`

Files:

- `command_spec.template.json`: launch and staging contract for a trusted command.
- `input.json`: minimal JSON payload passed to the command.
- `command_blueprint_workflow.json`: two connected `Command.External` Blueprint nodes.

Replace the executable placeholder with an absolute path to a trusted command before running the example.
