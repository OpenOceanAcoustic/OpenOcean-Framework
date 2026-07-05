import { Boxes, Cpu, GitBranch, Waypoints } from 'lucide-react';

const nodeGroups = [
  { icon: Boxes, name: 'Payload', count: 3 },
  { icon: GitBranch, name: 'Mapping', count: 5 },
  { icon: Cpu, name: 'Executor', count: 4 },
  { icon: Waypoints, name: 'Report', count: 2 },
];

export function NodeLibrary() {
  return (
    <aside className="library">
      <div className="library-heading">OpenOcean</div>
      <nav className="node-groups" aria-label="Node groups">
        {nodeGroups.map((group) => {
          const Icon = group.icon;
          return (
            <button className="node-group" key={group.name} type="button">
              <Icon size={17} />
              <span>{group.name}</span>
              <strong>{group.count}</strong>
            </button>
          );
        })}
      </nav>
    </aside>
  );
}
