#coding:utf-8
import os
import subprocess
import glob
import time
from pathlib import Path
import json
import pickle

IDA_PATH=Path("/home/test/my_program/idapro-9.0/idat64")
PLUGIN_PATH = "/home/test/my_lib/key_bb_adversary_dataset/Genius_model/featureExtractor/preprocessing_ida.py"  #必须绝对路径
OUTPUT_DIR="/home/test/my_lib/key_bb_adversary_dataset/Genius_model/temp_output"



def genius_get_embed(obj_file):
    cmd = f"{IDA_PATH} -A -S{PLUGIN_PATH} {obj_file}"
    result = subprocess.run(
        cmd,
        shell=True,
        stdout=subprocess.PIPE,  # 捕获标准输出
        stderr=subprocess.PIPE,  # 捕获标准错误
        text=True               # 返回文本（Python 3.7+）
    )

    # 打印输出和错误
    # print("STDOUT:", result.stdout)
    # print("STDERR:", result.stderr)
    # print("Return Code:", result.returncode)

    cfg_file=Path(OUTPUT_DIR)/f"{Path(obj_file).name}.cfg"
    with open (cfg_file,"rb") as f:
         raw_cfgs=pickle.load(f)
        
    func_acfg_list=raw_cfgs.raw_graph_list
    func_features={}
    for  func_acfg in func_acfg_list:
            acfg=func_acfg.old_g
            func_name=func_acfg.funcname
            func_features[func_name]=acfg

    return func_features
    
def main():
    input_obj_file="/home/test/my_lib/key_bb_adversary/CriticalBlockPass_llvm_12_module_analysis/coreutils_analysis/original_objs/cat_orig.o"
    output_dir = "/home/test/my_lib/key_bb_adversary_dataset/Genius_model/temp_output"  # 指定输出目录
    
    # 确保输出目录存在
    os.makedirs(output_dir, exist_ok=True)
    name_to_embedding=genius_get_embed(input_obj_file)

    # 保存为JSON文件
    output_path = Path(output_dir) / "function_embeddings.json"
    with open(output_path, 'w') as f:
        json.dump(name_to_embedding, f, indent=2)
    
    print(f"Saved embeddings for {len(name_to_embedding)} functions to {output_path}")

if __name__=="__main__":
    main()