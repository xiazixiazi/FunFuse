# -*- coding: utf-8 -*-
# import tensorflow as tf
import tensorflow.compat.v1 as tf

tf.disable_v2_behavior()

# from utils import *

import networkx as nx
import pickle
import numpy as np
from graphnnSiamese import graphnn


#coding:utf-8
import os
import subprocess
import glob
import time
from pathlib import Path
import json
import pickle
import shutil

HERE = os.path.dirname(os.path.abspath(__file__))
IDA_PATH = Path(os.environ.get("IDA_PATH") or shutil.which("idat64") or "/opt/idapro/idat64")
PLUGIN_PATH = os.path.join(HERE, "featureExtractor", "preprocessing_ida.py")
OUTPUT_DIR = os.environ.get("GEMINI_OUTPUT_DIR", os.path.join(HERE, "temp_output"))



def ida_process_feature(obj_file):
    os.makedirs(OUTPUT_DIR, exist_ok=True)
    os.environ["GEMINI_OUTPUT_DIR"] = OUTPUT_DIR
    cmd = f"{IDA_PATH} -c -A -S{PLUGIN_PATH} {obj_file}"
    result = subprocess.run(
        cmd,
        shell=True,
        stdout=subprocess.PIPE,  # 捕获标准输出
        stderr=subprocess.PIPE,  # 捕获标准错误
        text=True               # 返回文本（Python 3.7+）
    )
        # 打印输出和错误
    print("STDOUT:", result.stdout)
    print("STDERR:", result.stderr)
    print("Return Code:", result.returncode)

# 1. 初始化模型 (参数需与训练时一致)
gnn = graphnn(
    N_x=7,                    # 节点特征维度
    Dtype=tf.float32, 
    N_embed=64,               # 嵌入维度
    depth_embed=2,            # 嵌入网络深度
    N_o=64,                   # 输出维度
    ITER_LEVEL=5,             # 图迭代次数
    lr=1e-4
)

# 2. 加载预训练模型
gnn.init(LOAD_PATH=os.environ.get("GEMINI_MODEL_PATH", os.path.join(HERE, "saved_model", "graphnn-model_best")), LOG_PATH=None)

def load_file(path1):
    with open(path1, 'rb') as f1:
        cfg1 = pickle.load(f1)  # 假设取第一个函数
    obj_func_feature_dict={}
    for i in range(len(cfg1.raw_graph_list)):
        func_name=cfg1.raw_graph_list[i].funcname
        cfg1_nx = cfg1.raw_graph_list[i].g  # 假设取第一个函数

        # 获取邻接矩阵（SciPy稀疏矩阵）
        A_sparse = nx.adjacency_matrix(cfg1_nx)
        # 转为 dense numpy array，再转为 Python list
        A_list = A_sparse.todense().tolist()
        node_features=[]
        for x in range(len(cfg1_nx.nodes)):

            feathure_list_orig:list=cfg1_nx.nodes[x]['v']
            feathure_list_final=[len(feathure_list_orig[0]),len(feathure_list_orig[1]),]+feathure_list_orig[2:-1]
            node_features.append(feathure_list_final)
        obj_func_feature_dict[func_name]=[node_features,A_list]
    return obj_func_feature_dict

# # 节点特征 (7维)
# node_features = [
#     [0.2, 0.5, 0.1, 0, 1, 0, 0.3],  # 基本块1
#     [0.4, 0.1, 0.6, 1, 0, 0.2, 0]    # 基本块2
# ]

# # 邻接矩阵 (2x2)
# adj_matrix = [
#     [0, 1],  # 块1 -> 块2
#     [0, 0]   # 无出边
# ]

# class func_info():
#     def __init__(self):
#         self.node_features=node_features
#         self.adj_mat=adj_matrix
#         pass
# Gs=[func_info()]

# # 3. 准备单个函数的图数据
# func_graph = Gs[0]  # 取第一个函数图

# # 将图数据转换为模型输入格式
# X1 = np.expand_dims(func_graph.node_features, axis=0)  # 增加batch维度 [1, N, 7]
# mask1 = np.expand_dims(func_graph.adj_mat, axis=0)     # [1, N, N]

# # 4. 获取函数嵌入向量
# embedding = gnn.get_embed(X1, mask1)  # 返回形状 [1, 64] 的向量

# print("函数嵌入向量:", embedding[0])  # 取batch中第一个结果


def gemini_get_embed(obj_file):

    ida_process_feature(obj_file)
    file_path=f"{OUTPUT_DIR}/{Path(obj_file).name}.cfg"

    obj_func_feature_dict = load_file(file_path)
    func_embeddings={}
    for func_name in obj_func_feature_dict.keys():
        node_features=(obj_func_feature_dict[func_name][0])
        adj_mat=(obj_func_feature_dict[func_name][1])
        # 将图数据转换为模型输入格式
        X1 = np.expand_dims(node_features, axis=0)  # 增加batch维度 [1, N, 7]
        mask1 = np.expand_dims(adj_mat, axis=0)     # [1, N, N]
        pass
        # 获取函数嵌入向量
        embedding = gnn.get_embed(X1, mask1)  # 返回形状 [1, 64] 的向量
        func_embeddings[func_name]=embedding[0].tolist()
    return func_embeddings


if __name__ == "__main__":
    # 假设有两个图g1和g2（实际使用时需要从文件加载）
    # 每个图节点需包含特征向量 'v'
    # 示例图结构：
    # g1 = nx.Graph()
    # g1.add_node(0, v=[{1,2}, {3,4}, 5, 6, 7, 8, 9, 10])
    # g1.add_node(1, v=[{2,3}, {4,5}, 6, 7, 8, 9, 10, 11])
    
    # g2 = nx.Graph()
    # g2.add_node(0, v=[{1,2}, {3,4}, 5, 6, 7, 8, 9, 10])
    # g2.add_node(1, v=[{2,3}, {4,5}, 6, 7, 8, 9, 10, 1111])

    func1_path = "/tmp/gemini_test.o"
    func_name_embed=gemini_get_embed(func1_path)
