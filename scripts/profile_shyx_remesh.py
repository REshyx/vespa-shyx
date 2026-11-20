"""Run one cold Endpoint Apply with explicit settings and collect nested timings.

Use a matching ParaView pvpython. --settings accepts a previous profile JSON with
a properties object. Input/output geometry is never overwritten.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--plugin', required=True)
    parser.add_argument('--input', required=True)
    parser.add_argument('--settings', required=True)
    parser.add_argument('--log-dir', required=True)
    parser.add_argument('--report', required=True)
    parser.add_argument('--output', help='Optional VTP snapshot for validation after timing the Apply')
    args = parser.parse_args()
    log_root = Path(args.log_dir).resolve()
    if log_root.exists():
        raise RuntimeError('Use a fresh log directory to isolate this single Apply')
    os.environ['VESPA_LOG_ENABLED'] = '1'
    os.environ['VESPA_LOG_DIR'] = str(log_root)

    from paraview import servermanager, simple, vtk

    plugin = Path(args.plugin).resolve()
    plugin_sha256 = hashlib.sha256(plugin.read_bytes()).hexdigest()
    input_path = Path(args.input).resolve()
    input_stat = input_path.stat()
    input_sha256 = hashlib.sha256(input_path.read_bytes()).hexdigest()
    settings = json.loads(Path(args.settings).read_text(encoding='utf-8'))['properties']
    simple.LoadPlugin(str(plugin), remote=False)
    reader = simple.XMLPolyDataReader(FileName=[str(input_path)])
    start = time.perf_counter()
    reader.UpdatePipeline()
    read_ms = (time.perf_counter() - start) * 1000
    input_info = reader.GetDataInformation()
    print('INPUT', input_path, 'points', input_info.GetNumberOfPoints(),
          'cells', input_info.GetNumberOfCells(), flush=True)
    remesh = servermanager.filters.SHYXRemeshWithEndpoint(Input=reader)
    for name, value in settings.items():
        prop = remesh.SMProxy.GetProperty(name)
        if prop is None or prop.GetInformationOnly():
            raise RuntimeError('Unsupported saved setting: ' + name)
        remesh.SetPropertyWithName(name, value)
    backend = vtk.vtkSMPTools.GetBackend()
    print('BACKEND', backend, 'SETTINGS', json.dumps(settings), flush=True)
    start = time.perf_counter()
    remesh.UpdatePipeline()
    apply_ms = (time.perf_counter() - start) * 1000
    info = remesh.GetDataInformation()
    if info.GetNumberOfCells() == 0:
        raise RuntimeError('Remesh returned an empty output')
    logs = list(log_root.rglob('remesh.log'))
    if len(logs) != 1:
        raise RuntimeError('Expected exactly one remesh.log')
    phases = []
    pattern = re.compile(r'run=(\d+).*?stage="([^"]+)" duration_ms=([\d.]+)')
    for number, line in enumerate(logs[0].read_text(encoding='utf-8').splitlines(), 1):
        match = pattern.search(line)
        if match:
            phases.append({'run': int(match[1]), 'stage': match[2],
                           'duration_ms': float(match[3]), 'line': number})
    totals = [p for p in phases if p['stage'] == 'Endpoint total']
    if len(totals) != 1 or len({p['run'] for p in phases}) != 1:
        raise RuntimeError('Expected one complete Endpoint Apply run')
    for operation in ('split', 'collapse', 'flip', 'relaxation', 'projection'):
        if not any(p['stage'].endswith(' / ' + operation) for p in phases):
            raise RuntimeError('Missing CGAL operation timing: ' + operation)
    report = {
        'plugin': str(plugin), 'plugin_sha256': plugin_sha256,
        'plugin_file_changed_during_apply': hashlib.sha256(plugin.read_bytes()).hexdigest() != plugin_sha256,
        'input': str(input_path), 'input_bytes': input_stat.st_size,
        'input_sha256': input_sha256, 'input_mtime_ns': input_stat.st_mtime_ns,
        'input_file_changed_during_apply': input_path.stat().st_size != input_stat.st_size or
            input_path.stat().st_mtime_ns != input_stat.st_mtime_ns,
        'input_points': input_info.GetNumberOfPoints(), 'input_cells': input_info.GetNumberOfCells(),
        'vtk_smp_backend': backend, 'properties': settings,
        'reference_remesh_geometry': os.environ.get('VESPA_REMESH_REFERENCE') == '1',
        'reference_remesh_topology': os.environ.get('VESPA_REMESH_REFERENCE_TOPOLOGY') == '1',
        'reference_remesh_moves': os.environ.get('VESPA_REMESH_REFERENCE_MOVES') == '1',
        'read_ms': read_ms, 'apply_ms': apply_ms, 'points': info.GetNumberOfPoints(),
        'cells': info.GetNumberOfCells(), 'log': str(logs[0]), 'phases': phases,
    }
    tags = info.GetCellDataInformation().GetArrayInformation('EndpointIndex')
    report['endpoint_tag_range'] = list(tags.GetComponentRange(0)) if tags else None
    if args.output:
        snapshot = Path(args.output).resolve()
        if snapshot.exists() or snapshot == input_path:
            raise RuntimeError('Output snapshot must be a new file')
        simple.SaveData(str(snapshot), proxy=remesh)
        report['output_snapshot'] = str(snapshot)
    output = Path(args.report).resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print('RESULT', output, 'apply_ms', apply_ms, 'points', report['points'],
          'cells', report['cells'], flush=True)


if __name__ == '__main__':
    main()
